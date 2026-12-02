#include "MobilePlatform.h"

#include <iostream>
#include <string>
#include <vector>

using namespace std;

void NotifyOperator(const string& message) { cout << "[OPERATOR] " << message << endl; }
void EnableRGBDCamera()                    { cout << "[PI] Включение RGB-D камеры" << endl; }
void ProcessCameraData()                   { cout << "[PI] Обработка данных с камеры" << endl; }
bool IsObstacleDetected()                  { cout << "[PI] Проверка наличия препятствия" << endl; return true; }
void AddObstacleToGlobalMap()              { cout << "[PI] Нанесение препятствия на глобальную карту" << endl; }
void LabelSelection()                      { cout << "[PI] Выделение метки" << endl; }
bool IsObjectFound(size_t part)            { cout << "[PI] Проверка результата обнаружения" << endl; return part == 1; }

vector<Point> CalculateScanningRoute(const vector<Point>& path) {
    cout << "[PI] Вычисление маршрута сканирования" << endl;
    return { Point(400, 100), Point(400, 300) };
}

void RunCyclogram(MobilePlatform& robot, int testMode) {
    vector<vector<Point>> paths = {
        { Point(200, 0), Point(400, 100) }
    };

    for (size_t route = 0; route < paths.size(); route++) {
        cout << "\n====================================\n";
        cout << "[PI] Маршрут " << route + 1 << " из " << paths.size() << endl;
        cout << "====================================\n";

        for (size_t routePart = 0; routePart < paths[route].size(); routePart++) {
            cout << "\n[PI] Участок маршрута " << routePart + 1 << endl;

            string response;
            if (testMode == 2 && routePart == 1) {
                response = robot.simulateFault("SIM_OBSTACLE");
            } else if (testMode == 3 && routePart == 1) {
                response = robot.simulateFault("SIM_STUCK");
            } else {
                response = robot.moveToPoint(paths[route][routePart]);
            }

            if (response == "MOVE_COMPLETED") {
                cout << "[PI] Перемещение выполнено" << endl;
                continue;
            }

            else if (response == "COMMAND_NOT_CONFIRMED") {
                NotifyOperator("Команда не подтверждена! Откат на предыдущий шаг");
                if (routePart > 0) {
                    routePart -= 2; // -1 компенсация ++, -1 возврат
                }
                else {
                    routePart = -1; // for сделает ++ → 0
                }
                continue;
            }

            else if (response == "WHEEL_STUCK") {
                NotifyOperator("Колесо отвалилось или робот застрял!");
                return;
            }

            else if (response == "OBSTACLE_DETECTED") {
                NotifyOperator("Обнаружено препятствие");
                EnableRGBDCamera();
                ProcessCameraData();
                if (IsObstacleDetected()) {
                    AddObstacleToGlobalMap();
                }
                return;
            }
            else {
                NotifyOperator("Ошибка связи или неизвестный ответ Arduino");
                return;
            }
        }

        cout << "\n[PI] Подготовка к сканированию\n";
        EnableRGBDCamera();
        vector<Point> scanningRoute = CalculateScanningRoute(paths[route]);

        for (size_t part = 0; part < scanningRoute.size(); part++) {
            cout << "\n[PI] Участок сканирования " << part + 1 << endl;

            string response = robot.moveToScanPoint(scanningRoute[part]);

            if (response == "SCAN_READY") {
                cout << "[PI] Перемещение выполнено, сканируй" << endl;
                LabelSelection();

                if (IsObjectFound(part)) {
                    NotifyOperator("Объект обнаружен");
                    string approachRes = robot.moveForward(100.0);

                    if (approachRes == "MOVE_COMPLETED") {
                        cout << "[PI] Перемещение выполнено, метка найдена" << endl;
                        cout << "\n[PI] Маршрут " << route + 1 << " пройден\n";
                        break;
                    }

                    else if (approachRes == "COMMAND_NOT_CONFIRMED") {
                        NotifyOperator("Подъезд к метке не подтверждён, повтор");
                        continue; // IsObjectFound проверится снова
                    }

                    else if (approachRes == "WHEEL_STUCK") {
                        NotifyOperator("Колесо отвалилось");
                        return;
                    }
                } else {
                    NotifyOperator("Объект не обнаружен");
                }
            }

            else if (response == "COMMAND_NOT_CONFIRMED") {
                NotifyOperator("Команда сканирования не подтверждена! Откат назад");
                if (part > 0) part -= 2;
                else part = -1;
                continue;
            }
        }
    }

    NotifyOperator("конец");
}

int main(int argc, char* argv[]) {
    string port = (argc > 1) ? argv[1] : "/dev/ttyACM0";

    cout << "\nЗАПУСК RASPBERRY PI\n";
    MobilePlatform robot(port, 115200);
    if (!robot.isConnected()) {
        return 1;
    }

    cout << "\nВыберите режим тестирования:\n"
         << "  1 - Прогон всей циклограммы без аварийных случаев (движение до зоны + сканирование + подъезд к метке)\n"
         << "  2 - Тест реакции на препятствие (OBSTACLE_DETECTED -> включение RGBD -> нанесение на карту)\n"
         << "  3 - Тест аварии энкодера/колеса (WHEEL_STUCK -> сообщение оператору и аварийный стоп)\n"
         << "  4 - Выполнение одиночных команд (вперед, разворот, перемещение в координаты)\n"
         << "Выбор от 1 до 4: ";

    int mode = 1;
    if (!(cin >> mode)) mode = 1;

    if (mode >= 1 && mode <= 3) {
        RunCyclogram(robot, mode);
    } else if (mode == 4) {
        robot.moveForward(150.0);
        robot.rotate(90.0);
        robot.moveToPoint(Point(150, 150));
    }

    cout << "конец";
    return 0;
}