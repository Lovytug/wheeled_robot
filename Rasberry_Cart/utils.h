#pragma once
#include <string>
#include <cstdint>

struct Point {
    double x = 0.0;
    double y = 0.0;
    Point(double x_ = 0.0, double y_ = 0.0) : x(x_), y(y_) {}
};

enum class PlatformStatus {
    INIT,
    IDLE,
    RECEIVED,           // ACK от Arduino
    WAITING_ACK,        // Внутреннее состояние RPi
    MOVING,
    MOVE_COMPLETED,
    SCAN_READY,
    OBSTACLE_DETECTED,
    WHEEL_STUCK,
    CONNECTION_LOST,
    COMMAND_NOT_CONFIRMED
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

inline PlatformStatus stringToStatus(const std::string& str) {
    if (str == "IDLE") return PlatformStatus::IDLE;
    if (str == "MOVING") return PlatformStatus::MOVING;
    if (str == "MOVE_COMPLETED") return PlatformStatus::MOVE_COMPLETED;
    if (str == "SCAN_READY") return PlatformStatus::SCAN_READY;
    if (str == "OBSTACLE_DETECTED") return PlatformStatus::OBSTACLE_DETECTED;
    if (str == "WHEEL_STUCK") return PlatformStatus::WHEEL_STUCK;
    if (str == "RECEIVED") return PlatformStatus::RECEIVED;
    return PlatformStatus::INIT;
}

inline std::string statusToString(PlatformStatus s) {
    switch (s) {
    case PlatformStatus::INIT: return "INIT";
    case PlatformStatus::IDLE: return "IDLE";
    case PlatformStatus::RECEIVED: return "RECEIVED";
    case PlatformStatus::WAITING_ACK: return "WAITING_ACK";
    case PlatformStatus::MOVING: return "MOVING";
    case PlatformStatus::MOVE_COMPLETED: return "MOVE_COMPLETED";
    case PlatformStatus::SCAN_READY: return "SCAN_READY";
    case PlatformStatus::OBSTACLE_DETECTED: return "OBSTACLE_DETECTED";
    case PlatformStatus::WHEEL_STUCK: return "WHEEL_STUCK";
    case PlatformStatus::CONNECTION_LOST: return "CONNECTION_LOST";
    case PlatformStatus::COMMAND_NOT_CONFIRMED: return "COMMAND_NOT_CONFIRMED";
    }
    return "UNKNOWN";
}