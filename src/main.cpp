#include <Arduino.h>
#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "j1850vpw.h"
#include "index_html.h"
#include "j1850_logger.h"

// ==========================================
// 引脚定义
// ==========================================
#define J1850_RX_PIN 25
#define J1850_TX_PIN 26

// ==========================================
// WiFi 配置 (AP模式 - 无密码免加密模式，降低握手开销)
// ==========================================
const char* ssid = "GL8_InfoCenter";
const char* password = NULL; // 无密码开放热点

AsyncWebServer server(80);
AsyncWebSocket ws("/ws");
J1850VPW vpw;
J1850FlashLogger flashLogger;
bool rawWsLoggingEnabled = false;
volatile bool clearFlashLogsRequested = false;
volatile int8_t requestedRecordingState = -1;

// AsyncWebSocket runs in the AsyncTCP task. Keep VPW I/O in loop().
struct QueuedCommand { char action[32]; };
QueueHandle_t commandQueue = nullptr;

// J1850 库可能从 GPIO 中断中调用错误回调。回调里只能做固定内存的
// 计数，字符串、串口和 WebSocket 操作统一延迟到 loop() 执行。
static constexpr uint8_t J1850_ERROR_SLOT_COUNT = 12;
volatile uint32_t j1850ReadErrors[J1850_ERROR_SLOT_COUNT] = {};
volatile uint32_t j1850WriteErrors[J1850_ERROR_SLOT_COUNT] = {};

// 繁忙总线的原始帧数量远高于 WebSocket 的实际消费能力。
static constexpr uint32_t RAW_LOG_INTERVAL_MS = 100;
static constexpr uint8_t MAX_RX_FRAMES_PER_LOOP = 8;
uint32_t lastRawLogTime = 0;
uint32_t suppressedRawFrames = 0;
uint32_t totalRxFrames = 0;

// ==========================================
// 车辆数据状态
// ==========================================
int currentRpm = 0;
int currentSpeed = 0;
int currentTemp = 0;
float currentMaf = 0.0;
String currentFuel = "0.0";
String currentGear = "-";
float currentBat = 12.0;
bool currentBatValid = false;
float currentFuelLevel = 0.0f;
bool currentFuelLevelValid = false;
uint16_t fuelCounterRaw = 0;
uint32_t fuelTripCounts = 0;
float fuelCounterRate = 0.0f;
bool fuelCounterValid = false;
uint16_t lastFuelCounter = 0;
uint32_t lastFuelCounterTime = 0;
static constexpr float FUEL_COUNTS_PER_LITER = 23560.0f; // calibrated vs real idle MAF=4.07g/s (2026-12-27)
float calibratedFuelLph = 0.0f;
float calibratedFuelPer100Km = 0.0f;
bool calibratedFuelPer100KmValid = false;
uint32_t lastPassiveSpeedTime = 0;

bool enablePolling = false;
bool autoPollTriggered = false;
static constexpr uint32_t AUTO_POLL_DELAY_MS = 10000;
float currentAvgFuel = 0.0;
double totalFuelLiters = 0;
double totalDistanceKm = 0;
unsigned long lastCalcTime = 0;

float currentLoad = 0.0;
float currentThrottle = 0.0;
int currentIat = 0;
float currentStft = 0.0;
float currentLtft = 0.0;
float currentO2 = 0.0;
int currentMap = 0;          // kPa (PID 0x0B)
float currentTiming = 0.0f;  // deg (PID 0x0E)
uint8_t currentFuelSys = 0;  // Fuel system status (PID 0x03)

bool door_fl = false, door_fr = false, door_rl = false, door_rr = false;
bool trunk = false, key_in = false;
bool brakeLampSwitchActive = false;
bool tccBrakeSwitchActive = false;
int ign = 0; // 0: OFF, 1: ACC, 2: ON, 3: START

// 用于轮询标准 OBD2 数据的状态机
unsigned long lastPollTime = 0;
uint8_t pollStep = 0;
bool pollPending = false;
uint8_t pendingPollPid = 0;
uint32_t pendingPollSince = 0;
uint32_t pollAttempts = 0;
uint32_t pollTxSuccess = 0;
uint32_t pollTxFailures = 0;
uint32_t pollResponses = 0;
uint32_t pollTimeouts = 0;
uint16_t lastPollLatencyMs = 0;
static constexpr uint32_t POLL_GAP_MS = 250;
static constexpr uint32_t POLL_TIMEOUT_MS = 600;
static constexpr uint32_t DIAG_TIMEOUT_MS = 1200;
static constexpr uint32_t J1850_BUS_IDLE_TIMEOUT_MS = 50;

enum class DtcPhase : uint8_t {
    Idle, SendObd03, WaitObd43, SendGmMode19, WaitGmMode59
};
struct DtcTarget { uint8_t addr; const char* name; };
static const DtcTarget DTC_TARGETS[] = {
    {0x10, "PCM"},
    {0x28, "ABS"},
    {0x58, "SDM"},
    {0x60, "IPC"},
    {0xC0, "NODE_C0"},
};
struct ProbeCmd { uint8_t len; uint8_t data[7]; const char* label; };
static const ProbeCmd READONLY_PROBES[] = {
    {5, {0x6C, 0x10, 0xF1, 0x3C, 0x02, 0, 0}, "M3C 02 PCM"},
    {5, {0x6C, 0x10, 0xF1, 0x3C, 0x03, 0, 0}, "M3C 03 PCM"},
    {5, {0x6C, 0x10, 0xF1, 0x3C, 0x04, 0, 0}, "M3C 04 PCM"},
    {5, {0x6C, 0x10, 0xF1, 0x3C, 0x05, 0, 0}, "M3C 05 PCM"},
    {5, {0x6C, 0x10, 0xF1, 0x3C, 0x0A, 0, 0}, "M3C 0A PCM"},
    {5, {0x6C, 0x10, 0xF1, 0x3C, 0xC0, 0, 0}, "M3C C0 PCM"},
    {5, {0x6C, 0x10, 0xF1, 0x3C, 0xCB, 0, 0}, "M3C CB PCM"},
    {5, {0x6C, 0x28, 0xF1, 0x3C, 0x04, 0, 0}, "M3C 04 ABS"},
    {5, {0x6C, 0x28, 0xF1, 0x3C, 0xCB, 0, 0}, "M3C CB ABS"},
    {5, {0x6C, 0x58, 0xF1, 0x3C, 0x04, 0, 0}, "M3C 04 SDM"},
    {5, {0x6C, 0x60, 0xF1, 0x3C, 0x04, 0, 0}, "M3C 04 IPC"},
    {5, {0x6C, 0x60, 0xF1, 0x3C, 0xCB, 0, 0}, "M3C CB IPC"},
    {5, {0x6C, 0xC0, 0xF1, 0x3C, 0x04, 0, 0}, "M3C 04 C0"},
    {5, {0x6C, 0xC0, 0xF1, 0x3C, 0xCB, 0, 0}, "M3C CB C0"},
};
static constexpr uint8_t READONLY_PROBE_COUNT = sizeof(READONLY_PROBES) / sizeof(READONLY_PROBES[0]);
static const ProbeCmd FREEZE_PROBES[] = {
    {6, {0x68, 0x6A, 0xF1, 0x02, 0x02, 0x00, 0}, "FF DTC"},
    {6, {0x68, 0x6A, 0xF1, 0x02, 0x0C, 0x00, 0}, "FF RPM"},
    {6, {0x68, 0x6A, 0xF1, 0x02, 0x0D, 0x00, 0}, "FF Speed"},
    {6, {0x68, 0x6A, 0xF1, 0x02, 0x05, 0x00, 0}, "FF Temp"},
    {6, {0x68, 0x6A, 0xF1, 0x02, 0x0B, 0x00, 0}, "FF MAP"},
    {6, {0x68, 0x6A, 0xF1, 0x02, 0x06, 0x00, 0}, "FF STFT"},
    {6, {0x68, 0x6A, 0xF1, 0x02, 0x07, 0x00, 0}, "FF LTFT"},
    {6, {0x68, 0x6A, 0xF1, 0x02, 0x04, 0x00, 0}, "FF Load"},
};
static constexpr uint8_t FREEZE_PROBE_COUNT = sizeof(FREEZE_PROBES) / sizeof(FREEZE_PROBES[0]);
static const ProbeCmd MODE22_PROBES[] = {
    {6, {0x6C, 0x10, 0xF1, 0x22, 0x19, 0x40, 0}, "M22 1940 ATF"},
    {6, {0x6C, 0x10, 0xF1, 0x22, 0x11, 0x58, 0}, "M22 1158 ATF_Alt1"},
    {6, {0x6C, 0x10, 0xF1, 0x22, 0x19, 0x33, 0}, "M22 1933 ATF_Alt2"},
    {6, {0x6C, 0x10, 0xF1, 0x22, 0x12, 0x5A, 0}, "M22 125A InjPW_B1"},
    {6, {0x6C, 0x10, 0xF1, 0x22, 0x11, 0x05, 0}, "M22 1105 FTC_Alt"},
    {6, {0x6C, 0x10, 0xF1, 0x22, 0x11, 0x9D, 0}, "M22 119D Ext1"},
    {6, {0x6C, 0x10, 0xF1, 0x22, 0x11, 0x9F, 0}, "M22 119F Ext2"},
    {6, {0x6C, 0x10, 0xF1, 0x22, 0x11, 0xA2, 0}, "M22 11A2 Ext3"},
    {6, {0x6C, 0x10, 0xF1, 0x22, 0x12, 0x01, 0}, "M22 1201 Misfire"},
    {6, {0x6C, 0x10, 0xF1, 0x22, 0x19, 0x41, 0}, "M22 1941 Trans"},
};
static constexpr uint8_t MODE22_PROBE_COUNT = sizeof(MODE22_PROBES) / sizeof(MODE22_PROBES[0]);
static constexpr uint32_t READONLY_PROBE_GAP_MS = 750;
bool probeActive = false;
uint8_t probeMode = 0; // 0=Mode3C, 1=FreezeFrame, 2=Mode22
uint8_t probeIdx = 0;
uint32_t probeNextAt = 0;
static constexpr uint8_t DTC_TARGET_COUNT = sizeof(DTC_TARGETS) / sizeof(DTC_TARGETS[0]);
static constexpr uint8_t MAX_DTC_RESULTS = 16;
DtcPhase dtcPhase = DtcPhase::Idle;
uint32_t dtcPhaseSince = 0;
uint8_t dtcTargetIdx = 0;
bool dtcObdResponseSeen = false;
bool dtcEnhancedResponseSeen = false;
String dtcResults[MAX_DTC_RESULTS];
uint8_t dtcResultCount = 0;
bool pid00TestPending = false;
uint8_t diagPidExpected = 0x00;
uint32_t pid00TestSince = 0;
uint32_t diagPauseUntil = 0;
uint32_t tech2PauseUntil = 0;
bool tech2PausedLogged = false;
static constexpr uint32_t TECH2_SILENCE_MS = 30000;
static constexpr uint32_t PID00_TEST_TIMEOUT_MS = 1200;

String decodeGmDtc(const char* moduleName, uint8_t hi, uint8_t lo, uint8_t status) {
    static const char prefixes[] = "PCBU";
    char buf[40];
    snprintf(buf, sizeof(buf), "%s %c%u%X%X%X (0x%02X)",
             moduleName,
             prefixes[(hi >> 6) & 0x03],
             (unsigned)((hi >> 4) & 0x03),
             (unsigned)(hi & 0x0F),
             (unsigned)((lo >> 4) & 0x0F),
             (unsigned)(lo & 0x0F),
             (unsigned)status);
    return String(buf);
}

void recordDtcResult(const String& entry) {
    for (uint8_t i = 0; i < dtcResultCount; i++) {
        if (dtcResults[i] == entry) return;
    }
    if (dtcResultCount < MAX_DTC_RESULTS) {
        dtcResults[dtcResultCount++] = entry;
    }
}

String hexToString(uint8_t *buf, uint8_t size);
void sendLog(String msg);
void sendLoggerStatus();
void sendPollStatus();
bool parsePassiveClass2(const uint8_t *msg, uint8_t size);
void handleSerialCommands();
void dumpAllLogsToSerial();

String logSegmentPath(uint8_t segment) {
    char path[24];
    snprintf(path, sizeof(path), "/j1850_%02u.bin", segment);
    return String(path);
}

void handleError(J1850_Operations op, J1850_ERRORS err) {
    uint8_t slot = 0;
    switch (err) {
        case J1850_ERR_BUS_IS_BUSY:           slot = 1; break;
        case J1850_ERR_BUS_ERROR:             slot = 2; break;
        case J1850_ERR_RECV_NOT_CONFIGURATED: slot = 3; break;
        case J1850_ERR_PULSE_TOO_SHORT:        slot = 4; break;
        case J1850_ERR_PULSE_OUTSIDE_FRAME:   slot = 5; break;
        case J1850_ERR_ARBITRATION_LOST:       slot = 6; break;
        case J1850_ERR_PULSE_TOO_LONG:         slot = 7; break;
        case J1850_ERR_IFR_RX_NOT_SUPPORTED:  slot = 8; break;
        case J1850_ERR_CRC:                    slot = 9; break;
        case J1850_ERR_TX_ECHO_FAILED:         slot = 10; break;
        case J1850_ERR_TX_DATA_ECHO_FAILED:    slot = 11; break;
        default:                               slot = 0; break;
    }

    if (op == J1850_Read) {
        j1850ReadErrors[slot]++;
    } else {
        j1850WriteErrors[slot]++;
    }
}

void reportJ1850Errors() {
    static uint32_t lastReportTime = 0;
    if (millis() - lastReportTime < 1000) return;
    lastReportTime = millis();

    uint32_t readSnapshot[J1850_ERROR_SLOT_COUNT];
    uint32_t writeSnapshot[J1850_ERROR_SLOT_COUNT];

    noInterrupts();
    for (uint8_t i = 0; i < J1850_ERROR_SLOT_COUNT; i++) {
        readSnapshot[i] = j1850ReadErrors[i];
        writeSnapshot[i] = j1850WriteErrors[i];
        j1850ReadErrors[i] = 0;
        j1850WriteErrors[i] = 0;
    }
    interrupts();

    static const uint8_t errorCodes[J1850_ERROR_SLOT_COUNT] = {
        0xFF, 0x81, 0x82, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x90, 0x91, 0x92
    };

    for (uint8_t i = 0; i < J1850_ERROR_SLOT_COUNT; i++) {
        if (readSnapshot[i] > 0) {
            flashLogger.appendBusError(0, errorCodes[i], readSnapshot[i]);
            String msg = "J1850 READ error 0x" + String(errorCodes[i], HEX) +
                         " x" + String(readSnapshot[i]);
            Serial.println(msg);
            sendLog(msg);
        }
        if (writeSnapshot[i] > 0) {
            flashLogger.appendBusError(1, errorCodes[i], writeSnapshot[i]);
            String msg = "J1850 WRITE error 0x" + String(errorCodes[i], HEX) +
                         " x" + String(writeSnapshot[i]);
            Serial.println(msg);
            sendLog(msg);
        }
    }
}

// 广播 JSON 数据
void notifyClients() {
    String json = "{\"type\":\"data\",";
    json += "\"rpm\":" + String(currentRpm) + ",";
    json += "\"speed\":" + String(currentSpeed) + ",";
    json += "\"temp\":" + String(currentTemp) + ",";
    json += "\"fuel\":\"" + currentFuel + "\",";
    json += "\"avg_fuel\":\"" + String(currentAvgFuel, 1) + "\",";
    json += "\"maf\":" + String(currentMaf) + ",";
    json += "\"load\":" + String(currentLoad, 1) + ",";
    json += "\"throttle\":" + String(currentThrottle, 1) + ",";
    json += "\"iat\":" + String(currentIat) + ",";
    json += "\"stft\":" + String(currentStft, 1) + ",";
    json += "\"ltft\":" + String(currentLtft, 1) + ",";
    json += "\"o2\":" + String(currentO2, 2) + ",";
    json += "\"map\":" + String(currentMap) + ",";
    json += "\"timing\":" + String(currentTiming, 1) + ",";
    json += "\"fuel_sys\":" + String(currentFuelSys) + ",";
    json += "\"gear\":\"" + currentGear + "\",";
    json += "\"bat\":" + String(currentBat) + ",";
    json += "\"bat_valid\":" + String(currentBatValid ? "true" : "false") + ",";
    json += "\"fuel_level\":" + String(currentFuelLevel, 1) + ",";
    json += "\"fuel_level_valid\":" + String(currentFuelLevelValid ? "true" : "false") + ",";
    json += "\"fuel_counter\":" + String(fuelCounterRaw) + ",";
    json += "\"fuel_counter_rate\":" + String(fuelCounterRate, 1) + ",";
    json += "\"fuel_trip_counts\":" + String(fuelTripCounts) + ",";
    json += "\"fuel_lph\":" + String(calibratedFuelLph, 2) + ",";
    json += "\"fuel_per_100km\":" + String(calibratedFuelPer100Km, 1) + ",";
    json += "\"fuel_per_100km_valid\":" + String(calibratedFuelPer100KmValid ? "true" : "false") + ",";
    json += "\"fuel_trip_liters\":" + String(fuelTripCounts / FUEL_COUNTS_PER_LITER, 3) + ",";
    json += "\"trip_km\":" + String(totalDistanceKm, 2) + ",";
    json += "\"fuel_counts_per_liter\":" + String(FUEL_COUNTS_PER_LITER, 0) + ",";
    json += "\"fuel_counter_valid\":" + String(fuelCounterValid ? "true" : "false") + ",";
    json += "\"door_fl\":" + String(door_fl ? "true" : "false") + ",";
    json += "\"door_fr\":" + String(door_fr ? "true" : "false") + ",";
    json += "\"door_rl\":" + String(door_rl ? "true" : "false") + ",";
    json += "\"door_rr\":" + String(door_rr ? "true" : "false") + ",";
    json += "\"trunk\":" + String(trunk ? "true" : "false") + ",";
    json += "\"key_in\":" + String(key_in ? "true" : "false") + ",";
    json += "\"brake_active\":" + String(brakeLampSwitchActive ? "true" : "false") + ",";
    json += "\"tcc_brake_active\":" + String(tccBrakeSwitchActive ? "true" : "false") + ",";
    json += "\"ign\":" + String(ign);
    json += "}";
    ws.textAll(json);
}

void sendLog(String msg) {
    String json = "{\"type\":\"log\",\"msg\":\"" + msg + "\"}";
    ws.textAll(json);
}

void sendLoggerStatus() {
    String json = "{\"type\":\"logger\",";
    json += "\"available\":" + String(flashLogger.isAvailable() ? "true" : "false") + ",";
    json += "\"recording\":" + String(flashLogger.isEnabled() ? "true" : "false") + ",";
    json += "\"raw_ws\":" + String(rawWsLoggingEnabled ? "true" : "false") + ",";
    json += "\"frames\":" + String(flashLogger.framesWritten()) + ",";
    json += "\"events\":" + String(flashLogger.eventsWritten()) + ",";
    json += "\"dropped\":" + String(flashLogger.droppedFrames()) + ",";
    json += "\"used\":" + String((uint32_t)flashLogger.usedBytes()) + ",";
    json += "\"total\":" + String((uint32_t)flashLogger.totalBytes()) + ",";
    json += "\"segment\":" + String(flashLogger.currentSegment());
    json += "}";
    ws.textAll(json);
}

void sendPollStatus() {
    String json = "{\"type\":\"poll\",";
    json += "\"enabled\":" + String(enablePolling ? "true" : "false") + ",";
    json += "\"pending\":" + String(pollPending ? "true" : "false") + ",";
    json += "\"pid\":" + String(pendingPollPid) + ",";
    json += "\"attempts\":" + String(pollAttempts) + ",";
    json += "\"tx_ok\":" + String(pollTxSuccess) + ",";
    json += "\"tx_fail\":" + String(pollTxFailures) + ",";
    json += "\"responses\":" + String(pollResponses) + ",";
    json += "\"timeouts\":" + String(pollTimeouts) + ",";
    json += "\"latency_ms\":" + String(lastPollLatencyMs);
    json += "}";
    ws.textAll(json);
}

// Binary serial export protocol:
//   J1850_DUMP_V1_BEGIN\n
//   FILE <segment> <size>\n + exactly <size> raw bytes + \nEND_FILE <segment>\n
//   J1850_DUMP_V1_END\n
// The desktop receiver uses the announced byte count, so arbitrary binary
// payload (including newlines) cannot be mistaken for a protocol marker.
void dumpAllLogsToSerial() {
    if (!flashLogger.isAvailable()) {
        Serial.println("J1850_DUMP_ERROR LittleFS unavailable");
        return;
    }

    const bool resumeRecording = flashLogger.isEnabled();
    flashLogger.setEnabled(false);  // also flushes the in-memory buffer
    Serial.println("J1850_DUMP_V1_BEGIN");

    uint8_t buffer[256];
    for (uint8_t segment = 0; segment < 8; ++segment) {
        const String path = logSegmentPath(segment);
        if (!LittleFS.exists(path)) continue;

        File file = LittleFS.open(path, "r");
        if (!file) continue;
        const size_t fileSize = file.size();
        Serial.printf("FILE %u %u\n", segment, (unsigned)fileSize);
        while (file.available()) {
            const size_t count = file.read(buffer, sizeof(buffer));
            if (count == 0) break;
            Serial.write(buffer, count);
        }
        file.close();
        Serial.printf("\nEND_FILE %u\n", segment);
    }

    Serial.println("J1850_DUMP_V1_END");
    flashLogger.setEnabled(resumeRecording);
}

void handleSerialCommands() {
    static String command;
    while (Serial.available()) {
        const char ch = char(Serial.read());
        if (ch == '\r' || ch == '\n') {
            command.trim();
            if (command == "DUMPLOGS") {
                dumpAllLogsToSerial();
            } else if (command == "LISTLOGS") {
                for (uint8_t segment = 0; segment < 8; ++segment) {
                    const String path = logSegmentPath(segment);
                    if (LittleFS.exists(path)) {
                        File file = LittleFS.open(path, "r");
                        if (file) {
                            Serial.printf("LOG %u %u%s\n", segment, (unsigned)file.size(),
                                          segment == flashLogger.currentSegment() ? " CURRENT" : "");
                            file.close();
                        }
                    }
                }
            } else if (command == "CLEARLOGS CONFIRM") {
                // Deliberately require the confirmation suffix so an accidental
                // terminal command cannot destroy the only copy of a capture.
                flashLogger.clear();
                Serial.println("J1850_CLEAR_OK");
            } else if (command.length() > 0) {
                Serial.println("Commands: LISTLOGS, DUMPLOGS, CLEARLOGS CONFIRM");
            }
            command = "";
        } else if (command.length() < 32 && ch >= 0x20 && ch <= 0x7E) {
            command += ch;
        }
    }
}

void sendDtcResult(String* codes, int count) {
    String json = "{\"type\":\"dtc\",\"codes\":[";
    for(int i = 0; i < count; i++) {
        json += "\"" + codes[i] + "\"";
        if(i < count - 1) json += ",";
    }
    json += "]}";
    ws.textAll(json);
}

// 发送 J1850 数据的辅助函数 (库会自动在末尾计算并加上 CRC)
uint8_t sendJ1850(uint8_t* payload, uint8_t size, String desc) {
    sendLog("TX [" + desc + "]: " + hexToString(payload, size));
    flashLogger.appendTxAttempt(payload, size);
    // J1850_OK means local TX completed, not that a vehicle acknowledged it.
    const uint8_t result = vpw.send(payload, size, J1850_BUS_IDLE_TIMEOUT_MS);
    flashLogger.appendTxResult(result, payload, size);
    const uint8_t echoMask = vpw.lastSofEchoMask();
    flashLogger.appendState(4, echoMask);
    if (echoMask != 0 || result == J1850_ERR_TX_ECHO_FAILED) {
        String echoLog = "TX SOF RX samples 10/30/60/100/150us mask=0x" + String(echoMask, HEX);
        Serial.println(echoLog);
        sendLog(echoLog);
    }
    if (result != J1850_OK) {
        sendLog("TX FAILED [" + desc + "] error 0x" + String(result, HEX));
    }
    return result;
}

// 处理来自前端的双向控制指令
void handleCommand(String action) {
    if (action == "test_horn") {
        sendLog("BLOCKED: 喇叭控制帧尚未由 Tech2/维修资料验证");
    } else if (action == "test_sweep") {
        sendLog("BLOCKED: 仪表扫针控制帧尚未由 Tech2/维修资料验证");
    } else if (action == "test_lock") {
        sendLog("BLOCKED: 锁门控制帧尚未由 Tech2/维修资料验证");
    } else if (action == "test_unlock") {
        sendLog("BLOCKED: 解锁控制帧尚未由 Tech2/维修资料验证");
    } else if (action == "test_fan") {
        sendLog("BLOCKED: 风扇控制帧尚未由 Tech2/维修资料验证");
    } else if (action == "read_dtc") {
        if (dtcPhase != DtcPhase::Idle || pid00TestPending) {
            sendLog("DTC request blocked: another diagnostic is in progress");
        } else {
            if (pollPending) pollPending = false;
            dtcObdResponseSeen = false;
            dtcEnhancedResponseSeen = false;
            dtcTargetIdx = 0;
            dtcResultCount = 0;
            dtcPhase = DtcPhase::SendObd03;
            sendLog("DTC scan queued (auto-pausing polling): OBD 03 + GM Mode 19 (PCM/ABS/BCM/SDM/IPC)");
        }
    } else if (action == "clear_dtc") {
        sendLog("BLOCKED: 请先验证读取链路，再启用不可逆的故障码清除操作");
    } else if (action == "request_vin") {
        if (dtcPhase != DtcPhase::Idle || pid00TestPending) {
            sendLog("VIN request blocked: another diagnostic is in progress");
        } else {
            if (pollPending) pollPending = false;
            diagPauseUntil = millis() + 1000;
            // 请求车辆 VIN 码 (Mode 09)，期间自动暂停轮询 1s 避免撞帧
            uint8_t req[] = {0x68, 0x6A, 0xF1, 0x09, 0x02};
            sendJ1850(req, sizeof(req), "请求 VIN");
        }
    } else if (action == "test_pid00" || action == "test_pid20") {
        if (dtcPhase != DtcPhase::Idle || pid00TestPending) {
            sendLog("PID probe blocked: 请等待其他诊断结束");
        } else {
            if (pollPending) pollPending = false;
            const uint8_t targetPid = (action == "test_pid20") ? 0x20 : 0x00;
            uint8_t req[] = {0x68, 0x6A, 0xF1, 0x01, targetPid};
            String label = targetPid == 0x20 ? "Single PID 20" : "Single PID 00";
            const uint8_t result = sendJ1850(req, sizeof(req), label);
            if (result == J1850_OK) {
                pid00TestPending = true;
                diagPidExpected = targetPid;
                pid00TestSince = millis();
                sendLog(label + " TX OK" + String(enablePolling ? " (polling auto-paused)" : "") +
                        "; waiting for Mode 41 response");
            } else {
                sendLog(label + " TX FAILED error 0x" + String(result, HEX));
            }
        }
    } else if (action == "probe_readonly" || action == "read_freeze" || action == "probe_mode22") {
        if (dtcPhase != DtcPhase::Idle || pid00TestPending || probeActive) {
            sendLog("Probe blocked: another diagnostic is in progress");
        } else {
            if (pollPending) pollPending = false;
            probeActive = true;
            if (action == "read_freeze") probeMode = 1;
            else if (action == "probe_mode22") probeMode = 2;
            else probeMode = 0;
            probeIdx = 0;
            probeNextAt = 0;
            if (probeMode == 1) sendLog("Freeze Frame (Mode 02) read started (auto-pausing polling)");
            else if (probeMode == 2) sendLog("GM Mode 22 enhanced PID probe started (auto-pausing polling)");
            else sendLog("Mode 3C module ID probe started (auto-pausing polling)");
        }
    } else if (action == "enable_poll") {
        if (pid00TestPending) {
            sendLog("Polling blocked until PID 00 test finishes");
            sendPollStatus();
            return;
        }
        enablePolling = true;
        pollPending = false;
        lastPollTime = 0;
        flashLogger.appendState(1, 1);
        sendPollStatus();
    } else if (action == "disable_poll") {
        enablePolling = false;
        pollPending = false;
        flashLogger.appendState(1, 0);
        sendPollStatus();
    } else if (action == "enable_raw_log") {
        rawWsLoggingEnabled = true;
        flashLogger.appendState(2, 1);
        sendLoggerStatus();
    } else if (action == "disable_raw_log") {
        rawWsLoggingEnabled = false;
        flashLogger.appendState(2, 0);
        sendLoggerStatus();
    } else if (action == "enable_recording") {
        requestedRecordingState = 1;
    } else if (action == "disable_recording") {
        requestedRecordingState = 0;
    } else if (action == "clear_flash_logs") {
        // AsyncTCP 回调中不执行 Flash 擦除，交给 loop() 安全处理。
        clearFlashLogsRequested = true;
    }
}

// WebSocket 事件处理
void onEvent(AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type, void *arg, uint8_t *data, size_t len) {
    if (type == WS_EVT_CONNECT) {
        notifyClients();
        sendLoggerStatus();
        sendPollStatus();
    } else if (type == WS_EVT_DATA) {
        AwsFrameInfo *info = (AwsFrameInfo*)arg;
        if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT) {
            // AsyncWebSocket owns this buffer and does not promise an extra
            // byte after the payload. Copy by length instead of appending a
            // NUL terminator past the end of the supplied buffer.
            String msg;
            msg.reserve(len);
            for (size_t i = 0; i < len; ++i) msg += char(data[i]);
            if (msg.indexOf("\"action\":\"") > 0) {
                int start = msg.indexOf("\"action\":\"") + 10;
                int end = msg.indexOf("\"", start);
                String action = msg.substring(start, end);
                QueuedCommand command = {};
                action.toCharArray(command.action, sizeof(command.action));
                if (commandQueue == nullptr || xQueueSend(commandQueue, &command, 0) != pdTRUE) {
                    sendLog("Command queue full; request rejected");
                }
            }
        }
    }
}

String hexToString(uint8_t *buf, uint8_t size) {
    String res = "";
    for (int i = 0; i < size; i++) {
        char hex[4];
        sprintf(hex, "%02X ", buf[i]);
        res += hex;
    }
    return res;
}

// Decode standard GM Class 2 functional status broadcasts.  The functional
// command addresses defined by SAE J2178 use an even value; the corresponding
// status address on the wire is command + 1 (for example RPM 0x1A -> 0x1B).
// The final byte is the J1850 CRC, so every case checks that its payload fits
// before reading it.  Vehicle-specific/unknown messages remain in the raw log.
bool parsePassiveClass2(const uint8_t *msg, uint8_t size) {
    if (size < 5) return false;
    if ((msg[0] & 0x04) != 0) return false;  // Physical-addressed, not a broadcast signal
    if ((msg[1] & 0x01) == 0) return false;  // Even address is a command, not status data

    const uint8_t functionalAddress = msg[1] & 0xFE;
    const uint8_t secondaryId = msg[3] & 0x3F;
    bool updated = false;

    switch (functionalAddress) {
        case 0x12:  // Throttle
            if (secondaryId == 0x11 && size >= 6) {
                currentThrottle = msg[4] * 100.0f / 255.0f;
                updated = true;
            }
            break;

        case 0x1A:  // Engine RPM
            if ((secondaryId == 0x02 || secondaryId == 0x10) && size >= 7) {
                currentRpm = ((uint16_t(msg[4]) << 8) | msg[5]) / 4;
                updated = true;
            } else if (secondaryId == 0x01 && size >= 6) {
                currentRpm = msg[4] / 2;
                updated = true;
            }
            break;

        case 0x28:  // Vehicle speed
            if (secondaryId == 0x02 && size >= 7) {
                const uint16_t raw = (uint16_t(msg[4]) << 8) | msg[5];
                currentSpeed = (raw + 64) / 128;  // km/h, rounded
                lastPassiveSpeedTime = millis();
                updated = true;
            } else if (secondaryId == 0x01 && size >= 6) {
                currentSpeed = msg[4];
                lastPassiveSpeedTime = millis();
                updated = true;
            }
            break;

        case 0x32:  // Brake system status (wire address 0x33)
            // SAE Q-bit mapping for these two switch-active signals is
            // inverted: Q=0 means active/yes, Q=1 means inactive/no.
            if (secondaryId == 0x21) {
                tccBrakeSwitchActive = (msg[3] & 0x80) == 0;
                updated = true;
            } else if (secondaryId == 0x22) {
                brakeLampSwitchActive = (msg[3] & 0x80) == 0;
                updated = true;
            }
            break;

        case 0x3A:  // Transmission
            if ((secondaryId == 0x03 || secondaryId == 0x04 ||
                 secondaryId == 0x06 || secondaryId == 0x07) && size >= 6) {
                switch (msg[4]) {
                    case 0x01: currentGear = "R"; break;
                    case 0x02: currentGear = "D1"; break;
                    case 0x04: currentGear = "D2"; break;
                    case 0x08: currentGear = "D3"; break;
                    case 0x10: currentGear = "D4"; break;
                    case 0x20: currentGear = "D5"; break;
                    case 0x40: currentGear = "P"; break; // Park on typical 4/5-speed GM
                    case 0x80: currentGear = "N"; break;
                    default:   currentGear = "-"; break;
                }
                updated = true;
            }
            break;

        case 0x48:  // Engine coolant
            if (secondaryId == 0x10 && size >= 6) {
                currentTemp = int(msg[4]) - 40;
                updated = true;
            }
            break;

        case 0x72:  // Charging system
            if ((secondaryId == 0x01 || secondaryId == 0x02) && size >= 6) {
                currentBat = msg[4] / 16.0f;
                currentBatValid = true;
                updated = true;
            } else if (secondaryId == 0x08 && size >= 7) {
                currentBat = ((uint16_t(msg[4]) << 8) | msg[5]) / 100.0f;
                currentBatValid = true;
                updated = true;
            }
            break;

        case 0x82:  // Fuel system
            if (secondaryId == 0x0A && size >= 7) {
                const uint16_t value = (uint16_t(msg[4]) << 8) | msg[5];
                const uint32_t now = millis();
                if (fuelCounterValid && lastFuelCounterTime != 0) {
                    const uint32_t elapsed = now - lastFuelCounterTime;
                    const uint16_t delta = uint16_t(value - lastFuelCounter);
                    if (elapsed >= 50 && elapsed <= 3000 && delta <= 500) {
                        const float rate = delta * 1000.0f / elapsed;
                        fuelCounterRate = fuelCounterRate == 0.0f
                            ? rate : fuelCounterRate * 0.75f + rate * 0.25f;
                        fuelTripCounts += delta;
                        calibratedFuelLph = fuelCounterRate * 3600.0f / FUEL_COUNTS_PER_LITER;
                        if (currentSpeed > 1 && now - lastPassiveSpeedTime <= 2000) {
                            calibratedFuelPer100Km = calibratedFuelLph * 100.0f / currentSpeed;
                            calibratedFuelPer100KmValid = true;
                        } else {
                            calibratedFuelPer100KmValid = false;
                        }
                    } else if (elapsed > 3000 || delta > 500) {
                        fuelCounterRate = 0.0f;
                        calibratedFuelLph = 0.0f;
                        calibratedFuelPer100KmValid = false;
                        if (value < lastFuelCounter && delta > 500) fuelTripCounts = 0;
                    }
                }
                fuelCounterRaw = value;
                lastFuelCounter = value;
                lastFuelCounterTime = now;
                fuelCounterValid = true;
                updated = true;
            } else if (secondaryId == 0x12 && size >= 6) {
                currentFuelLevel = msg[4] * 100.0f / 255.0f;
                currentFuelLevelValid = true;
                updated = true;
            }
            break;

        case 0x86:  // Ignition switch
            if (secondaryId == 0x04 && size >= 6) {
                switch (msg[4]) {
                    case 0x01: ign = 1; break;  // ACC
                    case 0x02:
                    case 0x04: ign = 0; break;  // OFF/LOCK or OFF/UNLOCK
                    case 0x08: ign = 2; break;  // RUN
                    case 0x10: ign = 3; break;  // START
                    default: break;
                }
                updated = true;
            }
            break;

        default:
            break;
    }

    return updated;
}

void parseMessage(uint8_t *msg, uint8_t size) {
    bool updated = parsePassiveClass2(msg, size);

    totalRxFrames++;
    flashLogger.appendFrame(msg, size);

    // 检测到外部诊断仪(Tech2 / 扫描仪)在总线上活动时自动静默 30s，避免冲突并完整抓包。
    // 我们自己发送时库会屏蔽 RX 回读，因此接收到的 0xF0..0xF7 源地址帧来自外部设备。
    const bool fromExternalTester =
        (size >= 4) &&
        ((msg[2] >= 0xF0 && msg[2] <= 0xF7) ||
         (msg[1] == 0x6A && (msg[0] & 0x04) == 0));
    if (fromExternalTester) {
        tech2PauseUntil = millis() + TECH2_SILENCE_MS;
        if (pollPending) pollPending = false;
        if (!tech2PausedLogged) {
            tech2PausedLogged = true;
            flashLogger.appendState(1, 0);
            sendLog("External Tech2 detected; polling auto-paused 30s (passive capture)");
        }
    }
    const uint32_t nowMs = millis();
    if (nowMs - lastRawLogTime >= RAW_LOG_INTERVAL_MS) {
        String rawLog = "RX: " + hexToString(msg, size);
        if (suppressedRawFrames > 0) {
            rawLog += " (" + String(suppressedRawFrames) + " frames suppressed)";
            suppressedRawFrames = 0;
        }
        lastRawLogTime = nowMs;
        Serial.println(rawLog);
        if (rawWsLoggingEnabled) sendLog(rawLog);
    } else {
        suppressedRawFrames++;
    }

    // ==========================================
    // 1. 标准 OBD2 响应解析 (Mode 41)
    // ==========================================
    if (size >= 6 && msg[3] == 0x41) { 
        uint8_t pid = msg[4];
        if (pid00TestPending && pid == diagPidExpected && msg[1] == 0xF1) {
            pid00TestPending = false;
            sendLog("PID " + String(pid, HEX) + " TEST RESPONSE: " + hexToString(msg, size));
        }
        if (pollPending && pid == pendingPollPid) {
            const uint32_t latency = uint32_t(millis() - pendingPollSince);
            lastPollLatencyMs = uint16_t(latency > 65535U ? 65535U : latency);
            pollPending = false;
            pollResponses++;
            flashLogger.appendPollEvent(2, pid, lastPollLatencyMs);
            sendPollStatus();
        }
        if (pid == 0x0C && size >= 7) { // RPM
            currentRpm = ((msg[5] * 256) + msg[6]) / 4;
            updated = true;
        } else if (pid == 0x0D && size >= 6) { // Speed
            currentSpeed = msg[5];
            updated = true;
        } else if (pid == 0x05 && size >= 6) { // ECT
            currentTemp = msg[5] - 40;
            updated = true;
        } else if (pid == 0x10 && size >= 7) { // MAF
            currentMaf = ((msg[5] * 256) + msg[6]) / 100.0;
            updated = true;
        } else if (pid == 0x04 && size >= 6) { // Load
            currentLoad = (msg[5] * 100.0) / 255.0;
            updated = true;
        } else if (pid == 0x11 && size >= 6) { // Throttle
            currentThrottle = (msg[5] * 100.0) / 255.0;
            updated = true;
        } else if (pid == 0x0F && size >= 6) { // IAT
            currentIat = msg[5] - 40;
            updated = true;
        } else if (pid == 0x06 && size >= 6) { // STFT Bank 1
            currentStft = (msg[5] - 128.0) * 100.0 / 128.0;
            updated = true;
        } else if (pid == 0x07 && size >= 6) { // LTFT Bank 1
            currentLtft = (msg[5] - 128.0) * 100.0 / 128.0;
            updated = true;
        } else if (pid == 0x14 && size >= 6) { // O2 Bank 1 Sensor 1
            currentO2 = msg[5] / 200.0;
            updated = true;
        } else if (pid == 0x0B && size >= 6) { // MAP (kPa)
            currentMap = msg[5];
            updated = true;
        } else if (pid == 0x0E && size >= 6) { // Timing advance (deg)
            currentTiming = msg[5] / 2.0f - 64.0f;
            updated = true;
        } else if (pid == 0x03 && size >= 6) { // Fuel system status
            currentFuelSys = msg[5];
            updated = true;
        }
    }

    // ==========================================
    // 2. 故障码 (DTC) 响应解析预留
    // ==========================================
    // 标准 OBD2 DTC 返回 Mode 43
    if (size >= 4 && msg[3] == 0x43) {
        dtcObdResponseSeen = true;
        sendLog("!!! 收到标准 OBD 故障码响应，数据需要根据报文拼接");
    }
    if (probeActive && msg[1] == 0xF1 && size >= 4 &&
        (msg[3] == 0x5A || msg[3] == 0x59 || msg[3] == 0x62 || msg[3] == 0x7C || msg[3] == 0x7F)) {
        sendLog("PROBE RX: " + hexToString(msg, size));
    }
    if (probeActive && size >= 4 && msg[1] == 0x6B &&
        (msg[3] == 0x42 || msg[3] == 0x45 || msg[3] == 0x46)) {
        sendLog("PROBE OBD RX: " + hexToString(msg, size));
    }
    if (size >= 8 && msg[1] == 0xF1 && msg[3] == 0x59) {
        dtcEnhancedResponseSeen = true;
        const uint8_t srcAddr = msg[2];
        const char* modName = "MOD";
        for (uint8_t i = 0; i < DTC_TARGET_COUNT; i++) {
            if (DTC_TARGETS[i].addr == srcAddr) { modName = DTC_TARGETS[i].name; break; }
        }
        const uint8_t hi = msg[4], lo = msg[5], st = msg[6];
        if (hi == 0x00 && lo == 0x00) {
            sendLog(String(modName) + " Mode 59: 列表结束");
        } else {
            String decoded = decodeGmDtc(modName, hi, lo, st);
            recordDtcResult(decoded);
            sendLog("DTC: " + decoded);
        }
    }
    if (size >= 5 && msg[1] == 0xF1 && msg[3] == 0x7F && msg[4] == 0x19) {
        dtcEnhancedResponseSeen = true;
        sendLog("GM Mode 19 否定响应: " + hexToString(msg, size));
    }

    // ==========================================
    // 油耗计算逻辑 (依赖于轮询获得的 MAF 和 Speed)
    // ==========================================
    unsigned long now = millis();
    if (lastCalcTime == 0) lastCalcTime = now;
    float dt_hours = (now - lastCalcTime) / 3600000.0;
    lastCalcTime = now;

    if (currentMaf > 0 && currentSpeed > 0) {
        float lph = (currentMaf * 3600.0) / (14.7 * 717.0); 
        float l_per_100km = (lph / currentSpeed) * 100.0;
        currentFuel = String(l_per_100km, 1);
        
        // 累加计算平均油耗
        totalFuelLiters += lph * dt_hours;
        totalDistanceKm += currentSpeed * dt_hours;
        if (totalDistanceKm > 0.01) { // 跑了 10 米以上才开始算平均
            currentAvgFuel = (totalFuelLiters / totalDistanceKm) * 100.0;
        }
    } else if (currentSpeed == 0) {
        currentFuel = "怠速"; 
        if (currentMaf > 0) {
            float lph = (currentMaf * 3600.0) / (14.7 * 717.0);
            totalFuelLiters += lph * dt_hours; // 怠速也算油耗，但不算距离，拉高平均油耗
        }
    }
    
    if (updated) {
        notifyClients();
    }
}

void setup() {
    // 反相驱动硬件下，GPIO26=HIGH 才表示总线 PASSIVE(空闲)。
    // 尽早先锁存 HIGH 再切输出，缩短上电初始化期间拉高占线的窗口。
    digitalWrite(J1850_TX_PIN, HIGH);
    pinMode(J1850_TX_PIN, OUTPUT);

    Serial.begin(115200);
    commandQueue = xQueueCreate(8, sizeof(QueuedCommand));

    if (flashLogger.begin()) {
        flashLogger.appendState(0, 1);  // boot/session boundary in V2 logs
        Serial.printf("J1850 logger ready: %u/%u bytes used\n",
                      (unsigned)flashLogger.usedBytes(),
                      (unsigned)flashLogger.totalBytes());
    } else {
        Serial.println("J1850 logger disabled: LittleFS mount failed");
    }
    
    // 设置为无网关模式，允许手机保留蜂窝数据上网
    // (暂时注释掉，排除 iPhone "无法加入网络" 是由于 DHCP 分配 0.0.0.0 引起的兼容性问题)
    // WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(0, 0, 0, 0), IPAddress(255, 255, 255, 0));
    WiFi.softAP(ssid, password);
    Serial.print("AP IP: ");
    Serial.println(WiFi.softAPIP());

    server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
        request->send(200, "text/html", index_html);
    });

    server.on("/logs/status", HTTP_GET, [](AsyncWebServerRequest *request){
        String json = "{\"available\":" + String(flashLogger.isAvailable() ? "true" : "false") + ",";
        json += "\"recording\":" + String(flashLogger.isEnabled() ? "true" : "false") + ",";
        json += "\"frames\":" + String(flashLogger.framesWritten()) + ",";
        json += "\"events\":" + String(flashLogger.eventsWritten()) + ",";
        json += "\"dropped\":" + String(flashLogger.droppedFrames()) + ",";
        json += "\"used\":" + String((uint32_t)flashLogger.usedBytes()) + ",";
        json += "\"total\":" + String((uint32_t)flashLogger.totalBytes()) + ",";
        json += "\"segment\":" + String(flashLogger.currentSegment()) + "}";
        request->send(200, "application/json", json);
    });

    server.on("/logs/list", HTTP_GET, [](AsyncWebServerRequest *request){
        String json = "{\"current\":" + String(flashLogger.currentSegment()) + ",\"segments\":[";
        bool first = true;
        for (uint8_t segment = 0; segment < 8; ++segment) {
            const String path = logSegmentPath(segment);
            if (!LittleFS.exists(path)) continue;
            File file = LittleFS.open(path, "r");
            if (!file) continue;
            if (!first) json += ',';
            json += "{\"id\":" + String(segment) + ",\"size\":" + String((uint32_t)file.size()) + "}";
            first = false;
            file.close();
        }
        json += "]}";
        request->send(200, "application/json", json);
    });

    server.on("/logs/download", HTTP_GET, [](AsyncWebServerRequest *request){
        int segment = flashLogger.currentSegment();
        if (request->hasParam("segment")) segment = request->getParam("segment")->value().toInt();
        if (segment < 0 || segment >= 8) {
            request->send(400, "text/plain", "segment must be 0..7");
            return;
        }
        const String path = logSegmentPath(uint8_t(segment));
        if (!flashLogger.isAvailable() || !LittleFS.exists(path)) {
            request->send(404, "text/plain", "No J1850 log available");
            return;
        }
        request->send(LittleFS, path, "application/octet-stream", true);
    });

    ws.onEvent(onEvent);
    server.addHandler(&ws);
    server.begin();

    vpw.onError(handleError);
    vpw.init(J1850_RX_PIN, J1850_TX_PIN);

    Serial.println("System Ready.");
}

void loop() {
    handleSerialCommands();
    ws.cleanupClients();
    reportJ1850Errors();

    QueuedCommand queuedCommand = {};
    if (commandQueue != nullptr && xQueueReceive(commandQueue, &queuedCommand, 0) == pdTRUE) {
        handleCommand(String(queuedCommand.action));
    }

    if (clearFlashLogsRequested) {
        clearFlashLogsRequested = false;
        flashLogger.clear();
        sendLog("Flash J1850 logs cleared");
        sendLoggerStatus();
    }

    if (requestedRecordingState >= 0) {
        const bool enabled = requestedRecordingState == 1;
        requestedRecordingState = -1;
        if (enabled) flashLogger.setEnabled(true);
        flashLogger.appendState(3, enabled ? 1 : 0);
        flashLogger.setEnabled(enabled);
        sendLog(enabled ? "Flash J1850 recording enabled" : "Flash J1850 recording paused");
        sendLoggerStatus();
    }

    static uint8_t buff[BS]; 
    int8_t dataSize; 

    // 1. 读取总线数据
    uint8_t framesProcessed = 0;
    while (framesProcessed < MAX_RX_FRAMES_PER_LOOP &&
           (dataSize = vpw.tryGetReceivedFrame(buff)) > 0) {
        parseMessage(buff, dataSize);
        framesProcessed++;
    }

    // 繁忙总线下也给 Wi-Fi/lwIP 一个明确的调度机会。
    flashLogger.loop();
    delay(0);
    
    // Serialize DTC requests and suspend polling until the transaction ends.
    const uint32_t diagNow = millis();
    if (dtcPhase == DtcPhase::SendObd03) {
        uint8_t request[] = {0x68, 0x6A, 0xF1, 0x03};
        const uint8_t result = sendJ1850(request, sizeof(request), "OBD Mode 03 DTC");
        if (result == J1850_OK) {
            dtcPhase = DtcPhase::WaitObd43;
            dtcPhaseSince = millis();
        } else {
            sendLog("OBD Mode 03 TX failed; continuing with GM Mode 19");
            dtcPhase = DtcPhase::SendGmMode19;
        }
    } else if (dtcPhase == DtcPhase::WaitObd43 &&
               (dtcObdResponseSeen || diagNow - dtcPhaseSince >= DIAG_TIMEOUT_MS)) {
        sendLog(dtcObdResponseSeen ? "OBD Mode 43 response received"
                                   : "OBD Mode 03: no vehicle response");
        dtcPhase = DtcPhase::SendGmMode19;
    } else if (dtcPhase == DtcPhase::SendGmMode19) {
        if (dtcTargetIdx >= DTC_TARGET_COUNT) {
            sendDtcResult(dtcResults, dtcResultCount);
            sendLog("Multi-module Mode 19 scan done, total DTCs: " + String(dtcResultCount));
            dtcPhase = DtcPhase::Idle;
        } else {
            const DtcTarget& target = DTC_TARGETS[dtcTargetIdx];
            dtcEnhancedResponseSeen = false;
            // GM Class 2 Mode $19: StatusMask 0xC2 = Current/History DTCs, Group 0xFF 0x00 = All.
            uint8_t request[] = {0x6C, target.addr, 0xF1, 0x19, 0xC2, 0xFF, 0x00};
            String desc = String("Mode 19 ") + target.name;
            const uint8_t result = sendJ1850(request, sizeof(request), desc);
            if (result == J1850_OK) {
                dtcPhase = DtcPhase::WaitGmMode59;
                dtcPhaseSince = millis();
            } else {
                sendLog(desc + " TX failed, skipping");
                dtcTargetIdx++;
            }
        }
    } else if (dtcPhase == DtcPhase::WaitGmMode59 &&
               diagNow - dtcPhaseSince >= DIAG_TIMEOUT_MS) {
        const char* modName = (dtcTargetIdx < DTC_TARGET_COUNT) ? DTC_TARGETS[dtcTargetIdx].name : "MOD";
        sendLog(dtcEnhancedResponseSeen ? String(modName) + " Mode 19 completed"
                                        : String(modName) + " Mode 19: no response");
        dtcTargetIdx++;
        dtcPhase = DtcPhase::SendGmMode19;
    }

    // 2. 轮询基础数据 (支持上电 10 秒且检测到发动机运转/总线活跃后自动开启一次)
    if (!autoPollTriggered && millis() >= AUTO_POLL_DELAY_MS &&
        totalRxFrames >= 10 && currentRpm > 0) {
        autoPollTriggered = true;
        if (!enablePolling && dtcPhase == DtcPhase::Idle && !pid00TestPending) {
            enablePolling = true;
            pollPending = false;
            lastPollTime = 0;
            flashLogger.appendState(1, 1);
            sendLog("Auto polling enabled (10s after boot, engine running)");
            sendPollStatus();
        }
    }
    if (pid00TestPending && millis() - pid00TestSince >= PID00_TEST_TIMEOUT_MS) {
        pid00TestPending = false;
        sendLog("PID 0x" + String(diagPidExpected, HEX) + " TEST TIMEOUT: no valid Mode 41 response");
    }
    if (tech2PausedLogged && (int32_t)(millis() - tech2PauseUntil) >= 0) {
        tech2PausedLogged = false;
        sendLog("Tech2 idle 30s; polling auto-resumed");
    }
    if (probeActive && (int32_t)(millis() - probeNextAt) >= 0) {
        const ProbeCmd* list = (probeMode == 1) ? FREEZE_PROBES :
                               (probeMode == 2) ? MODE22_PROBES : READONLY_PROBES;
        const uint8_t total = (probeMode == 1) ? FREEZE_PROBE_COUNT :
                              (probeMode == 2) ? MODE22_PROBE_COUNT : READONLY_PROBE_COUNT;
        if (probeIdx >= total) {
            probeActive = false;
            sendLog(probeMode == 1 ? "Freeze Frame read finished; polling auto-resumed" :
                    probeMode == 2 ? "Mode 22 probe finished; polling auto-resumed" :
                                     "Mode 3C probe finished; polling auto-resumed");
        } else {
            const ProbeCmd& cmd = list[probeIdx++];
            uint8_t buf[7];
            memcpy(buf, cmd.data, cmd.len);
            sendJ1850(buf, cmd.len, String(cmd.label));
            probeNextAt = millis() + READONLY_PROBE_GAP_MS;
        }
    }
    if (enablePolling && dtcPhase == DtcPhase::Idle && !pid00TestPending && !probeActive &&
        (int32_t)(millis() - diagPauseUntil) >= 0 &&
        (int32_t)(millis() - tech2PauseUntil) >= 0) {
        const uint32_t now = millis();
        if (pollPending && now - pendingPollSince >= POLL_TIMEOUT_MS) {
            pollPending = false;
            pollTimeouts++;
            flashLogger.appendPollEvent(3, pendingPollPid, POLL_TIMEOUT_MS);
            sendLog("POLL TIMEOUT PID 0x" + String(pendingPollPid, HEX));
            sendPollStatus();
            lastPollTime = now;
        } else if (!pollPending && now - lastPollTime >= POLL_GAP_MS) {
            uint8_t req[5] = {0x68, 0x6A, 0xF1, 0x01, 0x00}; 
            const char* description = "Poll";
            switch (pollStep) {
                case 0: req[4] = 0x0C; description = "Poll RPM"; break;
                case 1: req[4] = 0x0D; description = "Poll Speed"; break;
                case 2: req[4] = 0x05; description = "Poll Temp"; break;
                case 3: req[4] = 0x10; description = "Poll MAF"; break;
                case 4: req[4] = 0x04; description = "Poll Load"; break;
                case 5: req[4] = 0x11; description = "Poll Throttle"; break;
                case 6: req[4] = 0x0F; description = "Poll IAT"; break;
                case 7: req[4] = 0x06; description = "Poll STFT B1"; break;
                case 8: req[4] = 0x07; description = "Poll LTFT B1"; break;
                case 9: req[4] = 0x14; description = "Poll O2"; break;
                case 10: req[4] = 0x03; description = "Poll FuelSysStatus"; break;
                case 11: req[4] = 0x0B; description = "Poll MAP"; break;
                case 12: req[4] = 0x0E; description = "Poll Timing"; break;
            }

            pendingPollPid = req[4];
            pollAttempts++;
            flashLogger.appendPollEvent(1, pendingPollPid);
            const uint8_t result = sendJ1850(req, sizeof(req), description);
            lastPollTime = now;
            if (result == J1850_OK) {
                pollTxSuccess++;
                pollPending = true;
                pendingPollSince = millis();
            } else {
                pollTxFailures++;
            }
            pollStep = (pollStep + 1) % 13;
            sendPollStatus();
        }
    }
}
