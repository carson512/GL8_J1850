#include "j1850_logger.h"

#include <LittleFS.h>

namespace {
constexpr uint32_t STATE_MAGIC = 0x4A565053;  // "JVPS"
constexpr uint32_t FILE_MAGIC = 0x4A565057;   // "JVPW"
constexpr uint8_t FILE_VERSION = 2;

struct LoggerState {
    uint32_t magic;
    uint8_t segment;
    uint8_t reserved[3];
    uint32_t generation;
};

struct SegmentHeader {
    uint32_t magic;
    uint8_t version;
    uint8_t segment;
    uint16_t reserved;
    uint32_t generation;
    uint32_t bootMillis;
};
}

String J1850FlashLogger::currentPath() const {
    char path[24];
    snprintf(path, sizeof(path), "/j1850_%02u.bin", _segment);
    return String(path);
}

bool J1850FlashLogger::begin() {
    // Auto-format only when the data partition cannot be mounted. This is the
    // dedicated PlatformIO filesystem partition used by this application.
    _available = LittleFS.begin(true);
    if (!_available) {
        _enabled = false;
        return false;
    }

    if (loadState()) {
        // Resume the current segment after a reboot. V2 records a boot state
        // event, so timestamp resets are explicit and harmless. Rotating here
        // would let repeated USB/DTR resets erase all history after 8 boots.
        if (!openCurrentSegment()) {
            _available = false;
            _enabled = false;
            return false;
        }
    } else {
        _segment = 0;
        _generation = 1;
        if (!writeSegmentHeader() || !saveState()) {
            _available = false;
            _enabled = false;
            return false;
        }
    }

    _lastFlush = millis();
    return true;
}

bool J1850FlashLogger::loadState() {
    File file = LittleFS.open("/j1850.idx", "r");
    if (!file) return false;

    LoggerState state{};
    const size_t count = file.read(reinterpret_cast<uint8_t*>(&state), sizeof(state));
    file.close();
    if (count != sizeof(state) || state.magic != STATE_MAGIC || state.segment >= SEGMENT_COUNT) {
        return false;
    }

    _segment = state.segment;
    _generation = state.generation;
    return true;
}

bool J1850FlashLogger::saveState() {
    LoggerState state{};
    state.magic = STATE_MAGIC;
    state.segment = _segment;
    state.generation = _generation;

    File file = LittleFS.open("/j1850.idx", "w");
    if (!file) return false;
    const bool ok = file.write(reinterpret_cast<const uint8_t*>(&state), sizeof(state)) == sizeof(state);
    file.close();
    return ok;
}

bool J1850FlashLogger::writeSegmentHeader() {
    SegmentHeader header{};
    header.magic = FILE_MAGIC;
    header.version = FILE_VERSION;
    header.segment = _segment;
    header.generation = _generation;
    header.bootMillis = millis();

    File file = LittleFS.open(currentPath(), "w");
    if (!file) return false;
    const bool ok = file.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header)) == sizeof(header);
    file.close();
    _segmentBytes = ok ? sizeof(header) : 0;
    return ok;
}

bool J1850FlashLogger::openCurrentSegment() {
    const String path = currentPath();
    if (!LittleFS.exists(path)) return writeSegmentHeader();

    File file = LittleFS.open(path, "r");
    if (!file) return false;
    SegmentHeader header{};
    const size_t headerBytes = file.read(reinterpret_cast<uint8_t*>(&header), sizeof(header));
    _segmentBytes = file.size();
    file.close();

    // Never mix V1 and V2 records in the same segment. Firmware upgrading
    // from V1 rotates exactly once; subsequent resets resume the V2 segment.
    if (headerBytes != sizeof(header) || header.magic != FILE_MAGIC ||
        header.version != FILE_VERSION || _segmentBytes >= SEGMENT_SIZE) {
        return rotateSegment();
    }
    return true;
}

bool J1850FlashLogger::rotateSegment() {
    _segment = (_segment + 1) % SEGMENT_COUNT;
    _generation++;
    const String path = currentPath();
    if (LittleFS.exists(path)) LittleFS.remove(path);
    if (!writeSegmentHeader()) return false;
    return saveState();
}

void J1850FlashLogger::appendFrame(const uint8_t* data, uint8_t size) {
    if (appendRecord(RECORD_RX_FRAME, data, size)) _framesWritten++;
}

void J1850FlashLogger::appendTxAttempt(const uint8_t* data, uint8_t size) {
    appendRecord(RECORD_TX_ATTEMPT, data, size);
}

void J1850FlashLogger::appendTxResult(uint8_t result, const uint8_t* data, uint8_t size) {
    uint8_t payload[16];
    if (size > sizeof(payload) - 1) size = sizeof(payload) - 1;
    payload[0] = result;
    if (data != nullptr && size > 0) memcpy(payload + 1, data, size);
    appendRecord(RECORD_TX_RESULT, payload, size + 1);
}

void J1850FlashLogger::appendBusError(uint8_t operation, uint8_t error, uint32_t count) {
    uint8_t payload[6] = {operation, error, 0, 0, 0, 0};
    memcpy(payload + 2, &count, sizeof(count));
    appendRecord(RECORD_BUS_ERROR, payload, sizeof(payload));
}

void J1850FlashLogger::appendState(uint8_t stateId, uint8_t value) {
    const uint8_t payload[2] = {stateId, value};
    appendRecord(RECORD_STATE, payload, sizeof(payload));
}

void J1850FlashLogger::appendPollEvent(uint8_t eventId, uint8_t pid, uint16_t value) {
    uint8_t payload[4] = {eventId, pid, 0, 0};
    memcpy(payload + 2, &value, sizeof(value));
    appendRecord(RECORD_POLL_EVENT, payload, sizeof(payload));
}

bool J1850FlashLogger::appendRecord(uint8_t type, const uint8_t* data, uint8_t size) {
    if (!_available || !_enabled || data == nullptr || size == 0) return false;

    // V2 record: type, millis (LE uint32), payload length, payload.
    const size_t recordSize = 1 + sizeof(uint32_t) + 1 + size;
    if (recordSize > BUFFER_SIZE) {
        _droppedFrames++;
        return false;
    }
    if (_bufferUsed + recordSize > BUFFER_SIZE && !flush()) {
        _droppedFrames++;
        return false;
    }

    const uint32_t timestamp = millis();
    _buffer[_bufferUsed++] = type;
    memcpy(_buffer + _bufferUsed, &timestamp, sizeof(timestamp));
    _bufferUsed += sizeof(timestamp);
    _buffer[_bufferUsed++] = size;
    memcpy(_buffer + _bufferUsed, data, size);
    _bufferUsed += size;
    if (type != RECORD_RX_FRAME) _eventsWritten++;
    return true;
}

bool J1850FlashLogger::flush() {
    if (!_available || _bufferUsed == 0) return _available;
    if (_writing) return false;
    _writing = true;

    bool ok = true;
    if (_segmentBytes + _bufferUsed > SEGMENT_SIZE) ok = rotateSegment();

    if (ok) {
        File file = LittleFS.open(currentPath(), "a");
        if (!file) {
            ok = false;
        } else {
            const size_t written = file.write(_buffer, _bufferUsed);
            file.flush();
            file.close();
            ok = written == _bufferUsed;
            if (ok) {
                _segmentBytes += written;
                _bytesWritten += written;
                _bufferUsed = 0;
            }
        }
    }

    _lastFlush = millis();
    _writing = false;
    if (!ok) _droppedFrames++;
    return ok;
}

void J1850FlashLogger::loop() {
    if (_enabled && _bufferUsed > 0 && millis() - _lastFlush >= FLUSH_INTERVAL_MS) {
        flush();
    }
}

void J1850FlashLogger::setEnabled(bool enabled) {
    if (_enabled && !enabled) flush();
    _enabled = enabled;
}

void J1850FlashLogger::clear() {
    if (!_available) return;
    _bufferUsed = 0;
    for (uint8_t i = 0; i < SEGMENT_COUNT; i++) {
        char path[24];
        snprintf(path, sizeof(path), "/j1850_%02u.bin", i);
        if (LittleFS.exists(path)) LittleFS.remove(path);
    }
    if (LittleFS.exists("/j1850.idx")) LittleFS.remove("/j1850.idx");
    _segment = 0;
    _generation++;
    _segmentBytes = 0;
    _framesWritten = 0;
    _eventsWritten = 0;
    _droppedFrames = 0;
    _bytesWritten = 0;
    writeSegmentHeader();
    saveState();
}

size_t J1850FlashLogger::usedBytes() const {
    return _available ? LittleFS.usedBytes() : 0;
}

size_t J1850FlashLogger::totalBytes() const {
    return _available ? LittleFS.totalBytes() : 0;
}
