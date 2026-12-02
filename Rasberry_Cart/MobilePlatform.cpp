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
    for (unsigned char c : data) crc ^= c;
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
    if (rawLine.rfind("MSG|", 0) != 0) return false;

    vector<size_t> pipePos;
    size_t pos = 0;
    while ((pos = rawLine.find('|', pos)) != string::npos) {
        pipePos.push_back(pos);
        ++pos;
    }

    // Должно быть ровно 6 разделителей '|'
    if (pipePos.size() != 6) return false;

    string typeStr = rawLine.substr(pipePos[0] + 1, pipePos[1] - pipePos[0] - 1);
    string lenStr  = rawLine.substr(pipePos[1] + 1, pipePos[2] - pipePos[1] - 1);
    string keyStr  = rawLine.substr(pipePos[2] + 1, pipePos[3] - pipePos[2] - 1);
    string msgStr  = rawLine.substr(pipePos[3] + 1, pipePos[4] - pipePos[3] - 1);
    string crcStr  = rawLine.substr(pipePos[4] + 1, pipePos[5] - pipePos[4] - 1);
    string endStr  = rawLine.substr(pipePos[5] + 1);

    if (endStr != "END") return false;

    size_t declaredLen = 0;
    try { declaredLen = stoull(lenStr);} catch (...) {return false; }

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
        state.status = PlatformStatus::CONNECTION_LOST;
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
    if (listenerThread.joinable()) listenerThread.join();
    if (serialFd >= 0) close(serialFd);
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
    return sendCommandAndWait("CMD", "FORWARD", payload.str(), PlatformStatus::MOVE_COMPLETED);
}

string MobilePlatform::rotate(double deltaThetaDeg) {
    ostringstream payload;
    payload << deltaThetaDeg;
    return sendCommandAndWait("CMD", "ROTATE", payload.str(), PlatformStatus::MOVE_COMPLETED);
}

string MobilePlatform::movePolar(double deltaThetaDeg, double distanceMm) {
    ostringstream payload;
    payload << deltaThetaDeg << ";" << distanceMm;
    return sendCommandAndWait("CMD", "MOVE", payload.str(), PlatformStatus::MOVE_COMPLETED);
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
    return sendCommandAndWait("CMD", "SCAN_MOVE", payload.str(), PlatformStatus::SCAN_READY);
}

string MobilePlatform::simulateFault(const string& faultCmd) {
    // "NEVER" — статус, который никогда не придёт; команда вернёт таймаут
    return sendCommandAndWait("SIM", faultCmd, "FAULT", PlatformStatus::INIT);
}

string MobilePlatform::sendCommandAndWait(
    const string& msgType,
    const string& key,
    const string& payload,
    PlatformStatus expectedDoneStatus)
{
    if (serialFd < 0) return statusToString(PlatformStatus::CONNECTION_LOST);

    const int MAX_RETRIES = 3;

    for (int attempt = 1; attempt <= MAX_RETRIES; ++attempt) {
        // 1. Отправляем команду
        {
            lock_guard<mutex> lock(mtx);
            state.status = PlatformStatus::WAITING_ACK;
        }

        string frame = buildFrame(msgType, key, payload);
        cout << "[RPi SEND] Попытка " << attempt << "/" << MAX_RETRIES
            << " | " << frame << "\n";

        string wirePacket = frame + "\n";
        write(serialFd, wirePacket.c_str(), wirePacket.size());

        // 2. Ждём ACK (RECEIVED) максимум 2 секунды
        unique_lock<mutex> lock(mtx);
        bool ackReceived = cv.wait_for(lock, chrono::seconds(2), [&]() {
            return state.status == PlatformStatus::RECEIVED ||
                state.status == PlatformStatus::OBSTACLE_DETECTED ||
                state.status == PlatformStatus::WHEEL_STUCK ||
                state.status == PlatformStatus::CONNECTION_LOST;
            });

        // Аварии прерывают сразу — не повторяем
        if (state.status == PlatformStatus::OBSTACLE_DETECTED ||
            state.status == PlatformStatus::WHEEL_STUCK ||
            state.status == PlatformStatus::CONNECTION_LOST) {
            return statusToString(state.status);
        }

        // 3. ACK не получен → «срамим» и повторяем
        if (!ackReceived) {
            cerr << "[ВНИМАНИЕ] Команда НЕ подтверждена Arduino (попытка "
                << attempt << "/" << MAX_RETRIES << ")\n";
            if (attempt < MAX_RETRIES) {
                lock.unlock();
                this_thread::sleep_for(chrono::milliseconds(500));
                continue;
            }
            // Все попытки исчерпаны
            state.status = PlatformStatus::COMMAND_NOT_CONFIRMED;
            return statusToString(PlatformStatus::COMMAND_NOT_CONFIRMED);
        }

        // 4. ✅ ACK получен → ждём завершения выполнения (20 сек)
        cout << "[RPi] ACK получен, жду выполнения...\n";
        bool completed = cv.wait_for(lock, chrono::seconds(20), [&]() {
            return state.status == expectedDoneStatus ||
                state.status == PlatformStatus::OBSTACLE_DETECTED ||
                state.status == PlatformStatus::WHEEL_STUCK ||
                state.status == PlatformStatus::CONNECTION_LOST;
            });

        if (!completed) state.status = PlatformStatus::CONNECTION_LOST;
        return statusToString(state.status);
    }

    return statusToString(PlatformStatus::COMMAND_NOT_CONFIRMED);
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
                if (!line.empty()) parseAndAnalyzeData(line);
            }
        }
    }
}

void MobilePlatform::parseAndAnalyzeData(const string& line) {
    ProtocolMessage msg;
    if (!parseFrame(line, msg)) return;

    lock_guard<mutex> lock(mtx);

    if (msg.type == "ACK" && msg.key == "RECEIVED") {
        state.status = PlatformStatus::RECEIVED;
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
        string newStatusStr, sx, sy, sth, srot, sstr;

        if (getline(ss, newStatusStr, ';') &&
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


            PlatformStatus newStatus = stringToStatus(newStatusStr);

            if (newStatus == PlatformStatus::MOVING) {
                state.status = PlatformStatus::MOVING;
                cout << "  [RPi LISTEN] [len=" << msg.length << " | tail=" << msg.tail
                     << "] «Еду!!» | X=" << state.x << " Y=" << state.y
                     << " Курс=" << state.theta << " град (Тики: "
                     << state.rotTicks << "/" << state.strTicks << ")\n";
            }

            else if (newStatus == PlatformStatus::MOVE_COMPLETED ||
                     newStatus == PlatformStatus::SCAN_READY) {
                state.status = newStatus;
                cout << "[RPi LISTEN] [type=" << msg.type << " | len=" << msg.length
                     << " | key=" << msg.key << " | tail=" << msg.tail
                     << "] «Выполнил, доехал!!» Статус: " << newStatusStr << "\n";
                cv.notify_all();
            }

            else if (newStatus == PlatformStatus::OBSTACLE_DETECTED ||
                     newStatus == PlatformStatus::WHEEL_STUCK) {
                state.status = newStatus;
                cout << "[RPi LISTEN] Аварийный статус от Arduino: " << newStatusStr
                     << " [tail=" << msg.tail << "]\n";
                cv.notify_all();
            }

            else if (newStatus == PlatformStatus::IDLE && 
                     state.status == PlatformStatus::INIT) {
                state.status = PlatformStatus::IDLE;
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