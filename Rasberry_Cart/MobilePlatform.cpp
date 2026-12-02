#include "MobilePlatform.h"

#include <iostream>
#include <vector>
#include <sstream>
#include <iomanip>
#include <cmath>
#include <cstring>
#include <chrono>
#include <algorithm>

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

using namespace std;

uint8_t MobilePlatform::calcChecksum(const string& data) {
    uint8_t crc = 0;
    for (unsigned char c : data) {
        crc ^= c;
    }
    return crc;
}

string MobilePlatform::toHex2(uint8_t val) {
    ostringstream oss;
    oss << uppercase << hex << setw(2) << setfill('0') << static_cast<int>(val);
    return oss.str();
}

string MobilePlatform::buildFrame(const string& type, const string& key, const string& message) {
    size_t len = message.size();
    string body = type + "|" + to_string(len) + "|" + key + "|" + message;
    string crcHex = toHex2(calcChecksum(body));
    string tail = crcHex + "|END";
    return "MSG|" + body + "|" + tail;
}

bool MobilePlatform::parseFrame(const string& rawLine, ProtocolMessage& outMsg) {
    // Ожидаемый формат: MSG|<type>|<length>|<key>|<message>|<crcHex>|END
    if (rawLine.rfind("MSG|", 0) != 0) {
        return false;
    }

    vector<size_t> pipePos;
    size_t pos = 0;
    while ((pos = rawLine.find('|', pos)) != string::npos) {
        pipePos.push_back(pos);
        ++pos;
    }

    // Должно быть ровно 6 разделителей '|'
    if (pipePos.size() != 6) {
        return false;
    }

    string typeStr = rawLine.substr(pipePos[0] + 1, pipePos[1] - pipePos[0] - 1);
    string lenStr  = rawLine.substr(pipePos[1] + 1, pipePos[2] - pipePos[1] - 1);
    string keyStr  = rawLine.substr(pipePos[2] + 1, pipePos[3] - pipePos[2] - 1);
    string msgStr  = rawLine.substr(pipePos[3] + 1, pipePos[4] - pipePos[3] - 1);
    string crcStr  = rawLine.substr(pipePos[4] + 1, pipePos[5] - pipePos[4] - 1);
    string endStr  = rawLine.substr(pipePos[5] + 1);

    if (endStr != "END") {
        return false;
    }

    size_t declaredLen = 0;
    try {
        declaredLen = stoull(lenStr);
    } catch (...) {
        return false;
    }

    if (declaredLen != msgStr.size()) {
        cerr << "[ПРОТОКОЛ] Несовпадение объема сообщения: заявлено " << declaredLen
             << ", фактически " << msgStr.size() << "\n";
        return false;
    }

    string body = typeStr + "|" + lenStr + "|" + keyStr + "|" + msgStr;
    string expectedCrc = toHex2(calcChecksum(body));
    string upperCrc = crcStr;
    transform(upperCrc.begin(), upperCrc.end(), upperCrc.begin(), ::toupper);

    if (upperCrc != expectedCrc) {
        cerr << "[ПРОТОКОЛ] Ошибка контрольной суммы в хвосте: получено " << upperCrc
             << ", ожидалось " << expectedCrc << "\n";
        return false;
    }

    outMsg.type    = typeStr;
    outMsg.length  = declaredLen;
    outMsg.key     = keyStr;
    outMsg.message = msgStr;
    outMsg.tail    = crcStr + "|" + endStr;
    return true;
}

MobilePlatform::MobilePlatform(const string& port, int baud)
    : portName(port), baudRate(baud)
{
    cout << "Открытие порта " << portName << " (скорость " << baudRate << ")...\n";

    if (!setupSerial()) {
        cerr << "Не удалось открыть порт Arduino: " << portName << "\n";
        state.status = "CONNECTION_LOST";
        return;
    }
    cout << "Ожидание Arduino\n";
    this_thread::sleep_for(chrono::seconds(2));
    tcflush(serialFd, TCIOFLUSH);

    // прослушивание
    running = true;
    listenerThread = thread(&MobilePlatform::listenerLoop, this);
    cout << "Прослушивание активно\n";
}

MobilePlatform::~MobilePlatform() {
    running = false;
    cv.notify_all();
    if (listenerThread.joinable()) {
        listenerThread.join();
    }
    if (serialFd >= 0) {
        close(serialFd);
    }
}

bool MobilePlatform::isConnected() const {
    return serialFd >= 0;
}

MobilePlatform::StateVector MobilePlatform::getState() {
    lock_guard<mutex> lock(mtx);
    return state;
}

string MobilePlatform::moveForward(double distanceMm) {
    ostringstream payload;
    payload << distanceMm;
    return sendCommandAndWait("CMD", "FORWARD", payload.str(), "MOVE_COMPLETED");
}

string MobilePlatform::rotate(double deltaThetaDeg) {
    ostringstream payload;
    payload << deltaThetaDeg;
    return sendCommandAndWait("CMD", "ROTATE", payload.str(), "MOVE_COMPLETED");
}

string MobilePlatform::movePolar(double deltaThetaDeg, double distanceMm) {
    ostringstream payload;
    payload << deltaThetaDeg << ";" << distanceMm;
    return sendCommandAndWait("CMD", "MOVE", payload.str(), "MOVE_COMPLETED");
}

string MobilePlatform::moveToPoint(const Point& target) {
    StateVector cur = getState();
    double dx = target.x - cur.x;
    double dy = target.y - cur.y;
    double d  = hypot(dx, dy);
    double targetAngle = atan2(dy, dx) * (180.0 / M_PI);
    double dTheta = targetAngle - cur.theta;

    while (dTheta > 180.0)  dTheta -= 360.0;
    while (dTheta < -180.0) dTheta += 360.0;

    cout << "[RPi] Перевод (" << cur.x << ", " << cur.y << ") -> (" << target.x << ", " << target.y
         << ") в полярные: theta=" << (int)dTheta << " град, d=" << (int)d << " мм\n";

    return movePolar(dTheta, d);
}

string MobilePlatform::moveToScanPoint(const Point& target, double nx, double ny) {
    StateVector cur = getState();
    double dx = target.x - cur.x;
    double dy = target.y - cur.y;
    double d  = hypot(dx, dy);
    double targetAngle = atan2(dy, dx) * (180.0 / M_PI);
    double dTheta = targetAngle - cur.theta;

    while (dTheta > 180.0)  dTheta -= 360.0;
    while (dTheta < -180.0) dTheta += 360.0;

    ostringstream payload;
    payload << dTheta << ";" << d << ";" << nx << ";" << ny;
    return sendCommandAndWait("CMD", "SCAN_MOVE", payload.str(), "SCAN_READY");
}

string MobilePlatform::simulateFault(const string& faultCmd) {
    return sendCommandAndWait("SIM", faultCmd, "FAULT", "NEVER");
}

string MobilePlatform::sendCommandAndWait(const string& msgType,
                                          const string& key,
                                          const string& payload,
                                          const string& expectedDoneStatus) {
    if (serialFd < 0) return "CONNECTION_LOST";

    {
        lock_guard<mutex> lock(mtx);
        state.status = "WAITING_ACK";
    }

    string frame = buildFrame(msgType, key, payload);
    cout << "[RPi SEND] Кадр протокола: " << frame << "\n";
    string wirePacket = frame + "\n";
    write(serialFd, wirePacket.c_str(), wirePacket.size());

    unique_lock<mutex> lock(mtx);
    bool ok = cv.wait_for(lock, chrono::seconds(20), [&]() {
        return state.status == expectedDoneStatus ||
               state.status == "OBSTACLE_DETECTED" ||
               state.status == "WHEEL_STUCK" ||
               state.status == "CONNECTION_LOST";
    });

    if (!ok) {
        state.status = "CONNECTION_LOST";
    }
    return state.status;
}

void MobilePlatform::listenerLoop() {
    string buffer;
    char chunk[128];

    while (running) {
        ssize_t n = read(serialFd, chunk, sizeof(chunk));
        if (n > 0) {
            buffer.append(chunk, static_cast<size_t>(n));
            size_t pos;
            while ((pos = buffer.find('\n')) != string::npos) {
                string line = buffer.substr(0, pos);
                buffer.erase(0, pos + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.empty()) {
                    parseAndAnalyzeData(line);
                }
            }
        }
    }
}

void MobilePlatform::parseAndAnalyzeData(const string& line) {
    ProtocolMessage msg;
    if (!parseFrame(line, msg)) {
        return;
    }

    lock_guard<mutex> lock(mtx);

    if (msg.type == "ACK" && msg.key == "RECEIVED") {
        state.status = "RECEIVED";
        cout << "[RPi LISTEN] [type=" << msg.type << " | len=" << msg.length
             << " | key=" << msg.key << " | msg=" << msg.message
             << " | tail=" << msg.tail << "] -> «Получил, еду!»\n";
        return;
    }

    if (msg.type == "ERR") {
        cerr << "[RPi LISTEN] Ошибка протокола от Arduino: key=" << msg.key
             << ", msg=" << msg.message << "\n";
        return;
    }

    if (msg.type == "STATE") {
        stringstream ss(msg.message);
        string newStatus, sx, sy, sth, srot, sstr;

        if (getline(ss, newStatus, ';') &&
            getline(ss, sx, ';') &&
            getline(ss, sy, ';') &&
            getline(ss, sth, ';') &&
            getline(ss, srot, ';') &&
            getline(ss, sstr, ';'))
        {
            try {
                state.x        = stod(sx);
                state.y        = stod(sy);
                state.theta    = stod(sth);
                state.rotTicks = stol(srot);
                state.strTicks = stol(sstr);
            } catch (...) {
                return;
            }

            if (newStatus == "MOVING") {
                state.status = "MOVING";
                cout << "  [RPi LISTEN] [len=" << msg.length << " | tail=" << msg.tail
                     << "] «Еду!!» | X=" << state.x << " Y=" << state.y
                     << " Курс=" << state.theta << " град (Тики: "
                     << state.rotTicks << "/" << state.strTicks << ")\n";
            }
            else if (newStatus == "MOVE_COMPLETED" || newStatus == "SCAN_READY") {
                state.status = newStatus;
                cout << "[RPi LISTEN] [type=" << msg.type << " | len=" << msg.length
                     << " | key=" << msg.key << " | tail=" << msg.tail
                     << "] «Выполнил, доехал!!» Статус: " << newStatus << "\n";
                cv.notify_all();
            }
            else if (newStatus == "OBSTACLE_DETECTED" || newStatus == "WHEEL_STUCK") {
                state.status = newStatus;
                cout << "[RPi LISTEN] Аварийный статус от Arduino: " << newStatus
                     << " [tail=" << msg.tail << "]\n";
                cv.notify_all();
            }
            else if (newStatus == "IDLE" && state.status == "INIT") {
                state.status = "IDLE";
            }
        }
    }
}

bool MobilePlatform::setupSerial() {
    serialFd = open(portName.c_str(), O_RDWR | O_NOCTTY);
    if (serialFd < 0) return false;

    struct termios tty;
    memset(&tty, 0, sizeof(tty));
    if (tcgetattr(serialFd, &tty) != 0) return false;

    cfsetospeed(&tty, B115200);
    cfsetispeed(&tty, B115200);

    tty.c_cflag = (tty.c_cflag & ~CSIZE) | CS8 | CLOCAL | CREAD;
    tty.c_cflag &= ~(PARENB | CSTOPB | CRTSCTS);
    tty.c_iflag = 0;
    tty.c_lflag = 0;
    tty.c_oflag = 0;
    tty.c_cc[VMIN]  = 0;
    tty.c_cc[VTIME] = 1;

    return tcsetattr(serialFd, TCSANOW, &tty) == 0;
}