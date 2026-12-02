#include <Arduino.h>

const float L = 250.0f; // Расстояние между центрами колес
const float C = 210.0f; // Длина окружности колеса
const float N = 360.0f; // Тиков на оборот

String status = "IDLE"; 
float x = 0.0f;
float y = 0.0f;
float theta = 0.0f;
long curRotTicks = 0, tarRotTicks = 0;
long curStrTicks = 0, tarStrTicks = 0;

int rotDir = 1;
bool isScanCmd = false;
unsigned long lastStepTime = 0;
unsigned long lastBroadcastTime = 0;

// XOR
uint8_t calcChecksum(const String& data) {
    uint8_t crc = 0;
    for (size_t i = 0; i < data.length(); i++) {
        crc ^= static_cast<uint8_t>(data[i]);
    }
    return crc;
}

String toHex2(uint8_t val) {
    char buf[4];
    snprintf(buf, sizeof(buf), "%02X", val);
    return String(buf);
}

// MSG|<TYPE>|<LEN>|<KEY>|<PAYLOAD>|<TAIL_CRC>|END
void sendProtocolFrame(const String& msgType, const String& key, const String& payload) {
    int len = payload.length();
    String body = msgType + "|" + String(len) + "|" + key + "|" + payload;
    String tail = toHex2(calcChecksum(body));
    Serial.println("MSG|" + body + "|" + tail + "|END");
}

void sendStateVector() {
    String payload = status + ";" +
                     String(x, 1) + ";" +
                     String(y, 1) + ";" +
                     String(theta, 1) + ";" +
                     String(curRotTicks) + ";" +
                     String(curStrTicks);
    sendProtocolFrame("STATE", "VECTOR", payload);
}

void startMovement(float dTheta, float dist, bool scanMode) {
    float S = (PI * fabs(dTheta) * L) / 360.0f;
    tarRotTicks = lround((S * N) / C);
    tarStrTicks = lround((fabs(dist) * N) / C);

    curRotTicks = 0;
    curStrTicks = 0;
    rotDir = (dTheta >= 0.0f) ? 1 : -1;
    isScanCmd = scanMode;

    sendProtocolFrame("ACK", "RECEIVED", "OK");
    status = "MOVING";
}

void executeParsedCommand(const String& key, const String& payload) {
    if (key == "MOVE") {
        int sep = payload.indexOf(';');
        float dTheta = (sep >= 0) ? payload.substring(0, sep).toFloat() : payload.toFloat();
        float dist   = (sep >= 0) ? payload.substring(sep + 1).toFloat() : 0.0f;
        startMovement(dTheta, dist, false);
    }
    else if (key == "SCAN_MOVE") {
        int s1 = payload.indexOf(';');
        int s2 = payload.indexOf(';', s1 + 1);
        float dTheta = (s1 >= 0) ? payload.substring(0, s1).toFloat() : 0.0f;
        float dist   = (s1 >= 0 && s2 > s1) ? payload.substring(s1 + 1, s2).toFloat() : 0.0f;
        startMovement(dTheta, dist, true);
    }
    else if (key == "FORWARD") {
        float dist = payload.toFloat();
        startMovement(0.0f, dist, false);
    }
    else if (key == "ROTATE") {
        float dTheta = payload.toFloat();
        startMovement(dTheta, 0.0f, false);
    }
    else if (key == "STOP") {
        status = "IDLE";
        sendStateVector();
    }
    else if (key == "SIM_OBSTACLE") {
        status = "OBSTACLE_DETECTED";
        sendStateVector();
        status = "IDLE";
    }
    else if (key == "SIM_STUCK") {
        status = "WHEEL_STUCK";
        sendStateVector();
    }
}

void handleRawInput(String line) {
    line.trim();
    if (line.length() == 0) return;

    if (line.startsWith("MSG|")) {
        int p[6];
        p[0] = 3;
        for (int i = 1; i < 6; i++) {
            p[i] = line.indexOf('|', p[i - 1] + 1);
            if (p[i] < 0) {
                sendProtocolFrame("ERR", "FORMAT", "BAD_DELIM");
                return;
            }
        }

        String msgType     = line.substring(p[0] + 1, p[1]);
        int declaredLen    = line.substring(p[1] + 1, p[2]).toInt();
        String key         = line.substring(p[2] + 1, p[3]);
        String payload     = line.substring(p[3] + 1, p[4]);
        String crcHex      = line.substring(p[4] + 1, p[5]);
        String tailEnd     = line.substring(p[5] + 1);

        if (tailEnd != "END") {
            sendProtocolFrame("ERR", "TAIL", "NO_END");
            return;
        }
        if (declaredLen != static_cast<int>(payload.length())) {
            sendProtocolFrame("ERR", "LEN", "MISMATCH");
            return;
        }

        String body = msgType + "|" + String(declaredLen) + "|" + key + "|" + payload;
        String expectedCrc = toHex2(calcChecksum(body));
        crcHex.toUpperCase();
        if (crcHex != expectedCrc) {
            sendProtocolFrame("ERR", "CRC", "CORRUPTED");
            return;
        }

        if (msgType == "CMD" || msgType == "SIM") {
            executeParsedCommand(key, payload);
        }
        return;
    }

    if (line.startsWith("MOVE;")) {
        int p1 = line.indexOf(';');
        int p2 = line.indexOf(';', p1 + 1);
        executeParsedCommand("MOVE", line.substring(p1 + 1, p2) + ";" + line.substring(p2 + 1));
    } else if (line.startsWith("FORWARD;")) {
        executeParsedCommand("FORWARD", line.substring(8));
    } else if (line.startsWith("ROTATE;")) {
        executeParsedCommand("ROTATE", line.substring(7));
    } else if (line == "SIM_OBSTACLE" || line == "SIM_STUCK" || line == "STOP") {
        executeParsedCommand(line, "");
    }
}

void setup() {
    Serial.begin(115200);
}

void loop() {
    unsigned long now = millis();

    if (Serial.available() > 0) {
        String cmd = Serial.readStringUntil('\n');
        handleRawInput(cmd);
    }

    if (status == "MOVING" && (now - lastStepTime >= 50)) {
        lastStepTime = now;

        if (curRotTicks < tarRotTicks) {
            long step = min(20L, tarRotTicks - curRotTicks);
            curRotTicks += step;
            float dS = (step * C) / N;
            theta += rotDir * ((dS * 360.0f) / (PI * L));
        }
        else if (curStrTicks < tarStrTicks) {
            long step = min(40L, tarStrTicks - curStrTicks);
            curStrTicks += step;
            float dDist = (step * C) / N;
            x += dDist * cos(theta * PI / 180.0f);
            y += dDist * sin(theta * PI / 180.0f);
        }
        else {
            status = isScanCmd ? "SCAN_READY" : "MOVE_COMPLETED";
            sendStateVector();
            status = "IDLE";
        }
    }

    if (now - lastBroadcastTime >= 100) {
        lastBroadcastTime = now;
        sendStateVector();
    }
}