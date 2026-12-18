#pragma once

#include <Arduino.h>

class J1850FlashLogger {
public:
    enum RecordType : uint8_t {
        RECORD_RX_FRAME  = 0xA5,
        RECORD_TX_ATTEMPT = 0xA6,
        RECORD_TX_RESULT  = 0xA7,
        RECORD_BUS_ERROR  = 0xA8,
        RECORD_STATE      = 0xA9,
        RECORD_POLL_EVENT = 0xAA,
    };

    bool begin();
    void loop();
    void appendFrame(const uint8_t* data, uint8_t size);
    void appendTxAttempt(const uint8_t* data, uint8_t size);
    void appendTxResult(uint8_t result, const uint8_t* data, uint8_t size);
    void appendBusError(uint8_t operation, uint8_t error, uint32_t count);
    void appendState(uint8_t stateId, uint8_t value);
    void appendPollEvent(uint8_t eventId, uint8_t pid, uint16_t value = 0);
    void setEnabled(bool enabled);
    bool isEnabled() const { return _enabled; }
    bool isAvailable() const { return _available; }
    void clear();
    bool flush();

    uint32_t framesWritten() const { return _framesWritten; }
    uint32_t eventsWritten() const { return _eventsWritten; }
    uint32_t droppedFrames() const { return _droppedFrames; }
    uint32_t bytesWritten() const { return _bytesWritten; }
    uint8_t currentSegment() const { return _segment; }
    String currentPath() const;
    size_t usedBytes() const;
    size_t totalBytes() const;

private:
    static constexpr uint8_t SEGMENT_COUNT = 8;
    static constexpr uint32_t SEGMENT_SIZE = 128 * 1024;
    static constexpr size_t BUFFER_SIZE = 4096;
    static constexpr uint32_t FLUSH_INTERVAL_MS = 2000;

    bool _available = false;
    bool _enabled = true;
    bool _writing = false;
    uint8_t _segment = 0;
    uint32_t _generation = 0;
    uint32_t _segmentBytes = 0;
    uint32_t _lastFlush = 0;
    uint32_t _framesWritten = 0;
    uint32_t _eventsWritten = 0;
    uint32_t _droppedFrames = 0;
    uint32_t _bytesWritten = 0;
    size_t _bufferUsed = 0;
    uint8_t _buffer[BUFFER_SIZE];

    bool appendRecord(uint8_t type, const uint8_t* data, uint8_t size);
    bool loadState();
    bool saveState();
    bool openCurrentSegment();
    bool rotateSegment();
    bool writeSegmentHeader();
};
