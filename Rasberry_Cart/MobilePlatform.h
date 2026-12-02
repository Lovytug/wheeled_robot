#pragma once

#include <string>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <cstdint>

struct Point {
    double x = 0.0;
    double y = 0.0;
    Point(double x_ = 0.0, double y_ = 0.0) : x(x_), y(y_) {}
};

// Протокол информационного взаимодействия:
// MSG|<type>|<length>|<key>|<payload>|<tail_crc>|<tail_marker>
struct ProtocolMessage {
    std::string type;       // Тип сообщения: CMD, ACK, STATE, SIM, ERR
    std::size_t length = 0; // Объем (длина поля message/payload в символах)
    std::string key;        // Ключ: MOVE, SCAN_MOVE, FORWARD, ROTATE, RECEIVED, VECTOR и т.д.
    std::string message;    // Само сообщение (полезная нагрузка)
    std::string tail;       // Хвост пакета: "<HEX_CRC>|END"
};

class MobilePlatform {
public:
    // Вектор состояния мобильной платформы
    struct StateVector {
        std::string status = "INIT"; // INIT, RECEIVED, IDLE, MOVING, MOVE_COMPLETED, SCAN_READY, OBSTACLE_DETECTED, WHEEL_STUCK
        double x = 0.0;
        double y = 0.0;
        double theta = 0.0;
        long rotTicks = 0;
        long strTicks = 0;
    };

private:
    int serialFd = -1;
    std::string portName;
    int baudRate;

    StateVector state;
    std::mutex mtx;
    std::condition_variable cv;
    std::atomic<bool> running{false};
    std::thread listenerThread; // поток прослушивания

public:
    // настройка скорости, открытие порта и подъем потока
    MobilePlatform(const std::string& port, int baud = 115200);
    ~MobilePlatform();

    MobilePlatform(const MobilePlatform&) = delete;
    MobilePlatform& operator=(const MobilePlatform&) = delete;

    bool isConnected() const;
    StateVector getState();

    // движение вперед на расстояние d (мм)
    std::string moveForward(double distanceMm);

    // разворот на месте на угол theta (град)
    std::string rotate(double deltaThetaDeg);

    // движение по полярным координатам (theta, d)
    std::string movePolar(double deltaThetaDeg, double distanceMm);

    // перемещение в целевые координаты (x, y)
    std::string moveToPoint(const Point& target);

    // перемещение в точку сканирования с нормалью (nx, ny)
    std::string moveToScanPoint(const Point& target, double nx = 0.0, double ny = 1.0);

    // тестовая имитация препятствия или поломки колеса на Arduino
    std::string simulateFault(const std::string& faultCmd);

private:
    static uint8_t calcChecksum(const std::string& data);
    static std::string toHex2(uint8_t val);
    static std::string buildFrame(const std::string& type, const std::string& key, const std::string& message);
    static bool parseFrame(const std::string& rawLine, ProtocolMessage& outMsg);

    // отправка и проверка выполнения
    std::string sendCommandAndWait(const std::string& msgType,
                                   const std::string& key,
                                   const std::string& payload,
                                   const std::string& expectedDoneStatus);
    void listenerLoop();
    void parseAndAnalyzeData(const std::string& line);
    bool setupSerial();
};