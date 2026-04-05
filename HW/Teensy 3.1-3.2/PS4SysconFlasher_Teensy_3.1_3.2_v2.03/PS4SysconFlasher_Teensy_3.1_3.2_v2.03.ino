/*
 * PS4SysconFlasher - Teensy 3.1 / 3.2 Edition
 * Firmware v2.03
 *
 * PS4 Syscon Tools by Abkarino & EgyCnq
 * Teensy 3.1/3.2 (MK20DX256, ARM Cortex-M4 @ 72 MHz) port
 *
 * ---------- Wiring ----------
 *
 *   Teensy 3.1/3.2          PS4 Syscon board
 *   ------------------       ----------------
 *   Pin 1  (TX1)  ---[150Ω]--+-- TOOL0
 *   Pin 0  (RX1)  -----------+
 *   Pin 6         -------------- nRESET  (active LOW)
 *   3.3V          -------------- VCC     (only if powering syscon from Teensy)
 *   GND           -------------- GND
 *
 * Pins 0 and 1 share the same TOOL0 wire (half-duplex UART).
 * The 150 Ω resistor limits current when both sides drive simultaneously.
 *
 * ---------- Build ----------
 * 1. Install Arduino IDE >= 1.8  +  Teensyduino >= 1.57
 * 2. Board: "Teensy 3.2 / 3.1"
 * 3. USB Type: "Serial"
 * 4. CPU Speed: 72 MHz
 * 5. Sketch -> Upload
 */

#include <Arduino.h>

// ============================================================
// Firmware version  (reported to PC tool via CMD_PING/INFO)
// ============================================================
#define FW_VER_MAJOR   0x02
#define FW_VER_MINOR   0x03

// ============================================================
// Pin assignments  (Teensy 3.1 / 3.2 logical pin numbers)
// ============================================================
#define PIN_TOOL0_TX   1   // Serial1 TX  ->  150 Ω  ->  TOOL0
#define PIN_TOOL0_RX   0   // Serial1 RX  <----------->  TOOL0
#define PIN_NRESET     6   // Syscon nRESET  (drive LOW to assert reset)

// ============================================================
// PC -> Flasher command bytes
// ============================================================
#define CMD_PING            0x00
#define CMD_INFO            0x01
#define CMD_READ_BLOCK      0x02
#define CMD_READ_CHIP       0x03
#define CMD_ERASE_BLOCK     0x04
#define CMD_ERASE_CHIP      0x05
#define CMD_WRITE_BLOCK     0x06
#define CMD_WRITE_BLOCK_EX  0x07
#define CMD_SET_DATA        0x0A
#define CMD_INIT            0x10
#define CMD_UNINIT          0x20
#define CMD_RESET           0x80

// ============================================================
// Flasher -> PC response codes
// ============================================================
#define RESP_OK             0x00
#define RESP_ERR_INT        0xF0
#define RESP_ERR_READ       0xF1
#define RESP_ERR_ERASE      0xF4
#define RESP_ERR_WRITE      0xF6
#define RESP_ERR_CMD_LEN    0xFA
#define RESP_ERR_CMD_EXEC   0xFE
#define RESP_ERR            0xFF

// ============================================================
// Syscon flash geometry
// ============================================================
#define SYSCON_BLOCK_SIZE    0x400u   // 1024 bytes / block
#define SYSCON_TOTAL_BLOCKS  0x200u   // 512 blocks  = 512 KB

// ============================================================
// RL78/G13 serial-programming protocol constants
// ============================================================
#define RL78_BAUD         115200UL

#define RL78_SOH          0x01   // Start of frame
#define RL78_STX          0x02   // Start of data packet
#define RL78_ETX          0x03   // End of frame / data packet
#define RL78_EOT          0x04   // End of data stream
#define RL78_ACK          0x06   // Acknowledged
#define RL78_NACK         0x15   // Not acknowledged

// RL78 command codes (Renesas RL78 Serial Programming Spec)
#define RL78_CMD_RESET        0x00
#define RL78_CMD_SET_BRR      0x9A   // Set baud-rate register
#define RL78_CMD_READ         0x10   // Read flash memory
#define RL78_CMD_BLOCK_ERASE  0x22   // Erase one block
#define RL78_CMD_CHIP_ERASE   0x20   // Erase entire chip
#define RL78_CMD_WRITE        0x40   // Write (program) flash
#define RL78_CMD_BLANK_CHECK  0x32   // Blank-check a range

// RL78 write granularity: 256 bytes per write command
#define RL78_WRITE_UNIT  256

// ============================================================
// Module state
// ============================================================
static bool    s_inOCDMode = false;

// 1 KB block buffer (fits easily in the 64 KB SRAM of MK20DX256)
static uint8_t s_block[SYSCON_BLOCK_SIZE];

// Write-staging buffer used by CMD_SET_DATA / CMD_WRITE_BLOCK*
static uint8_t s_writeBuf[SYSCON_BLOCK_SIZE];

// ============================================================
// Free-RAM estimate (Teensyduino / ARM Cortex-M4)
// ============================================================
static uint16_t freeRam()
{
    char stackTop;
    extern char _end;   // linker symbol: end of BSS = start of heap
    int32_t fr = (int32_t)(&stackTop) - (int32_t)(&_end);
    if (fr < 0)      return 0;
    if (fr > 65535)  return 65535;
    return (uint16_t)fr;
}

// ============================================================
// RL78 low-level helpers
// ============================================================

// Compute 2's-complement checksum over (len_byte || data[0..len-1])
static uint8_t rl78_checksum(uint8_t frameLen, const uint8_t *data, uint8_t dataLen)
{
    uint16_t s = frameLen;
    for (uint8_t i = 0; i < dataLen; i++) s += data[i];
    return (uint8_t)((~s + 1u) & 0xFF);
}

// Send one byte; then discard the loopback echo that appears on RX1
// because TX1 and RX1 share the same wire.
static void rl78_tx(uint8_t b)
{
    Serial1.write(b);
    Serial1.flush();
    uint32_t t = millis();
    while (!Serial1.available()) {
        if (millis() - t > 50) return;   // guard against missing echo
    }
    Serial1.read();   // discard echo
}

// Receive one byte with a millisecond timeout; returns -1 on timeout.
static int rl78_rx(uint32_t timeoutMs = 1000)
{
    uint32_t t = millis();
    while (!Serial1.available()) {
        if (millis() - t > timeoutMs) return -1;
    }
    return Serial1.read();
}

// Send a complete RL78 command frame:
//   SOH  |  LEN  |  data[0..dataLen-1]  |  SUM  |  ETX
static void rl78_send_frame(const uint8_t *data, uint8_t dataLen)
{
    uint8_t sum = rl78_checksum(dataLen, data, dataLen);
    rl78_tx(RL78_SOH);
    rl78_tx(dataLen);
    for (uint8_t i = 0; i < dataLen; i++) rl78_tx(data[i]);
    rl78_tx(sum);
    rl78_tx(RL78_ETX);
}

// Receive a response frame.  Returns the status byte (RL78_ACK / RL78_NACK)
// or -1 on framing / timeout error.
// If dst != nullptr the payload bytes after the status byte are copied there.
// timeoutMs controls how long to wait for the SOH header byte.
static int rl78_recv_frame(uint8_t *dst = nullptr, uint16_t dstLen = 0, uint16_t *outLen = nullptr, uint32_t timeoutMs = 2000)
{
    if (outLen) *outLen = 0;

    if (rl78_rx(timeoutMs) != RL78_SOH) return -1;

    int lb = rl78_rx(1000);
    if (lb < 0) return -1;
    uint8_t frameLen = (uint8_t)lb;

    // Scratch buffer – largest expected frame is 7 bytes (BRR response etc.)
    uint8_t buf[260];
    for (uint8_t i = 0; i < frameLen && i < sizeof(buf); i++) {
        int b = rl78_rx(1000);
        if (b < 0) return -1;
        buf[i] = (uint8_t)b;
    }

    int sb = rl78_rx(1000);   // checksum
    int eb = rl78_rx(1000);   // ETX
    if (eb != RL78_ETX) return -1;

    // Validate checksum
    uint8_t expected = rl78_checksum(frameLen, buf, frameLen);
    if ((uint8_t)sb != expected) return -1;

    uint8_t status = (frameLen > 0) ? buf[0] : 0xFF;

    if (dst && dstLen > 0 && frameLen > 1) {
        uint16_t n = (uint16_t)(frameLen - 1);
        if (n > dstLen) n = dstLen;
        memcpy(dst, &buf[1], n);
        if (outLen) *outLen = n;
    }

    return status;
}

// ============================================================
// RL78 higher-level operations
// ============================================================

// Enter flash-programming mode via break + reset sequence,
// then confirm the baud rate with the Set-BRR command.
// PS4 Syscon RL78/G13 runs at 20 MHz -> BRR 0x0A gives ~115200 baud.
static bool rl78_enter_prog_mode()
{
    // Flush stale RX data
    while (Serial1.available()) Serial1.read();

    // Assert RESET
    digitalWrite(PIN_NRESET, LOW);
    delayMicroseconds(500);

    // Drive TOOL0 LOW (break) while RESET is held
    Serial1.end();
    pinMode(PIN_TOOL0_TX, OUTPUT);
    digitalWrite(PIN_TOOL0_TX, LOW);
    delayMicroseconds(500);

    // Release RESET while keeping break on TOOL0
    digitalWrite(PIN_NRESET, HIGH);
    delayMicroseconds(200);

    // Release break (TOOL0 idles HIGH), re-enable UART
    digitalWrite(PIN_TOOL0_TX, HIGH);
    delayMicroseconds(100);
    Serial1.begin(RL78_BAUD);
    delay(3);

    while (Serial1.available()) Serial1.read();

    // Send Set-BRR command
    // Fields: CMD | BRR | Frequency[2:0] | CLK_IN | Voltage
    //   BRR  = 0x0A  (115200 baud at 20 MHz system clock)
    //   Freq = 0x00314E  (= 201550; × 100 Hz ≈ 20.155 MHz)
    //   CLK_IN = 0x00 (internal oscillator)
    //   Voltage = 0x28 (3.3 V range)
    const uint8_t setBRR[] = {
        RL78_CMD_SET_BRR,
        0x0A,
        0x00, 0x31, 0x4E,
        0x00,
        0x28
    };
    rl78_send_frame(setBRR, sizeof(setBRR));

    return (rl78_recv_frame() == RL78_ACK);
}

// Issue a soft reset and deassert RESET line; call before closing.
static void rl78_exit_prog_mode()
{
    const uint8_t cmd[] = { RL78_CMD_RESET };
    rl78_send_frame(cmd, 1);
    delay(2);
    digitalWrite(PIN_NRESET, HIGH);
}

// Read one 1024-byte flash block into dst[].
// The RL78 returns: ACK frame, then N × STX data packets, then EOT.
static bool rl78_read_block(uint16_t blkIdx, uint8_t *dst)
{
    uint32_t sa = (uint32_t)blkIdx * SYSCON_BLOCK_SIZE;
    uint32_t ea = sa + SYSCON_BLOCK_SIZE - 1u;

    const uint8_t cmd[] = {
        RL78_CMD_READ,
        (uint8_t)(sa >> 16), (uint8_t)(sa >> 8), (uint8_t)sa,
        (uint8_t)(ea >> 16), (uint8_t)(ea >> 8), (uint8_t)ea
    };
    rl78_send_frame(cmd, sizeof(cmd));

    if (rl78_recv_frame() != RL78_ACK) return false;

    // Receive STX-framed data packets until EOT
    uint16_t got = 0;
    while (got < SYSCON_BLOCK_SIZE) {
        int marker = rl78_rx(3000);
        if (marker == RL78_EOT) break;
        if (marker != RL78_STX) return false;

        int lb = rl78_rx(1000);
        if (lb < 0) return false;
        uint16_t pktLen = (lb == 0) ? 256u : (uint16_t)lb;

        for (uint16_t i = 0; i < pktLen; i++) {
            int b = rl78_rx(1000);
            if (b < 0) return false;
            if (got < SYSCON_BLOCK_SIZE) dst[got++] = (uint8_t)b;
        }
        rl78_rx(500);   // SUM byte
        rl78_rx(500);   // ETX byte
    }

    return (got >= SYSCON_BLOCK_SIZE);
}

// Erase one 1024-byte flash block.
static bool rl78_erase_block(uint16_t blkIdx)
{
    uint32_t ba = (uint32_t)blkIdx * SYSCON_BLOCK_SIZE;
    const uint8_t cmd[] = {
        RL78_CMD_BLOCK_ERASE,
        (uint8_t)(ba >> 16), (uint8_t)(ba >> 8), (uint8_t)ba
    };
    rl78_send_frame(cmd, sizeof(cmd));
    return (rl78_recv_frame(nullptr, 0, nullptr, 5000) == RL78_ACK);
}

// Erase entire chip.
static bool rl78_chip_erase()
{
    const uint8_t cmd[] = { RL78_CMD_CHIP_ERASE };
    rl78_send_frame(cmd, 1);
    return (rl78_recv_frame(nullptr, 0, nullptr, 30000) == RL78_ACK);
}

// Write one 1024-byte flash block (src[]) in 256-byte chunks.
static bool rl78_write_block(uint16_t blkIdx, const uint8_t *src)
{
    uint32_t baseAddr = (uint32_t)blkIdx * SYSCON_BLOCK_SIZE;

    for (uint16_t off = 0; off < SYSCON_BLOCK_SIZE; off += RL78_WRITE_UNIT) {
        uint32_t wa = baseAddr + off;

        // Frame: CMD | ADDR[2:0] | COUNT[1:0] | DATA[256]
        uint8_t frame[6 + RL78_WRITE_UNIT];
        frame[0] = RL78_CMD_WRITE;
        frame[1] = (uint8_t)(wa >> 16);
        frame[2] = (uint8_t)(wa >> 8);
        frame[3] = (uint8_t)wa;
        frame[4] = (uint8_t)(RL78_WRITE_UNIT >> 8);
        frame[5] = (uint8_t)(RL78_WRITE_UNIT & 0xFF);
        memcpy(&frame[6], src + off, RL78_WRITE_UNIT);

        rl78_send_frame(frame, sizeof(frame));
        if (rl78_recv_frame() != RL78_ACK) return false;
    }
    return true;
}

// Blank-check one 1024-byte block.  Returns true if all 0xFF.
static bool rl78_is_blank(uint16_t blkIdx)
{
    uint32_t sa = (uint32_t)blkIdx * SYSCON_BLOCK_SIZE;
    uint32_t ea = sa + SYSCON_BLOCK_SIZE - 1u;
    const uint8_t cmd[] = {
        RL78_CMD_BLANK_CHECK,
        (uint8_t)(sa >> 16), (uint8_t)(sa >> 8), (uint8_t)sa,
        (uint8_t)(ea >> 16), (uint8_t)(ea >> 8), (uint8_t)ea
    };
    rl78_send_frame(cmd, sizeof(cmd));
    return (rl78_recv_frame() == RL78_ACK);
}

// ============================================================
// USB-Serial helpers
// ============================================================

// Read exactly n bytes from USB Serial; 10-second inter-byte timeout.
static bool usb_read(uint8_t *buf, uint16_t n)
{
    uint16_t got = 0;
    uint32_t t = millis();
    while (got < n) {
        if (Serial.available()) {
            buf[got++] = (uint8_t)Serial.read();
            t = millis();
        }
        if (millis() - t > 10000) return false;
    }
    return true;
}

// ============================================================
// Arduino setup / loop
// ============================================================
void setup()
{
    Serial.begin(115200);   // USB Serial to PC (baud ignored for USB)

    pinMode(PIN_NRESET, OUTPUT);
    digitalWrite(PIN_NRESET, HIGH);   // deassert reset

    // Keep TOOL0 idle-HIGH until we actually enter programming mode
    pinMode(PIN_TOOL0_TX, OUTPUT);
    digitalWrite(PIN_TOOL0_TX, HIGH);
}

void loop()
{
    if (!Serial.available()) return;
    uint8_t cmd = (uint8_t)Serial.read();

    switch (cmd) {

    // ----------------------------------------------------------
    // CMD_PING (0x00) followed immediately by CMD_INFO (0x01)
    // PC sends two bytes [0x00, 0x01] and reads back 4 bytes:
    //   [VERSION_MAJOR, VERSION_MINOR, FREE_RAM_HI, FREE_RAM_LO]
    // ----------------------------------------------------------
    case CMD_PING: {
        uint32_t t = millis();
        while (!Serial.available()) {
            if (millis() - t > 500) break;
        }
        if (Serial.available() && (uint8_t)Serial.read() == CMD_INFO) {
            uint16_t fr = freeRam();
            Serial.write(FW_VER_MAJOR);
            Serial.write(FW_VER_MINOR);
            Serial.write((uint8_t)(fr >> 8));
            Serial.write((uint8_t)(fr & 0xFF));
        } else {
            Serial.write(FW_VER_MAJOR);   // ping-only fallback
        }
        break;
    }

    // ----------------------------------------------------------
    // CMD_INIT (0x10): enter RL78 flash-programming mode
    // Returns 0x00 on success, error code on failure.
    // ----------------------------------------------------------
    case CMD_INIT: {
        if (rl78_enter_prog_mode()) {
            s_inOCDMode = true;
            Serial.write(RESP_OK);
        } else {
            s_inOCDMode = false;
            Serial.write(RESP_ERR_CMD_EXEC);
        }
        break;
    }

    // ----------------------------------------------------------
    // CMD_UNINIT (0x20): exit programming mode
    // ----------------------------------------------------------
    case CMD_UNINIT: {
        if (s_inOCDMode) {
            rl78_exit_prog_mode();
            s_inOCDMode = false;
        }
        Serial.write(RESP_OK);
        break;
    }

    // ----------------------------------------------------------
    // CMD_RESET (0x80): soft-reset the flasher state
    // ----------------------------------------------------------
    case CMD_RESET: {
        if (s_inOCDMode) rl78_exit_prog_mode();
        s_inOCDMode = false;
        Serial1.end();
        digitalWrite(PIN_NRESET, HIGH);
        break;
    }

    // ----------------------------------------------------------
    // CMD_READ_BLOCK (0x02)
    // PC sends: [startHi, startLo, endHi, endLo]  (4 bytes)
    // Flasher replies: SYSCON_BLOCK_SIZE bytes per block, in order.
    // ----------------------------------------------------------
    case CMD_READ_BLOCK: {
        uint8_t p[4];
        if (!usb_read(p, 4)) { Serial.write(RESP_ERR_CMD_LEN); break; }

        uint16_t startBlk = ((uint16_t)p[0] << 8) | p[1];
        uint16_t endBlk   = ((uint16_t)p[2] << 8) | p[3];

        if (!s_inOCDMode || startBlk > endBlk || endBlk >= SYSCON_TOTAL_BLOCKS) {
            memset(s_block, RESP_ERR, SYSCON_BLOCK_SIZE);
            for (uint16_t i = startBlk; i <= endBlk; i++)
                Serial.write(s_block, SYSCON_BLOCK_SIZE);
            break;
        }

        for (uint16_t blk = startBlk; blk <= endBlk; blk++) {
            if (!rl78_read_block(blk, s_block))
                memset(s_block, 0xFF, SYSCON_BLOCK_SIZE);
            Serial.write(s_block, SYSCON_BLOCK_SIZE);
        }
        break;
    }

    // ----------------------------------------------------------
    // CMD_READ_CHIP (0x03)
    // No additional parameters.
    // Flasher streams all 512 blocks in 0x80-byte chunks.
    // ----------------------------------------------------------
    case CMD_READ_CHIP: {
        if (!s_inOCDMode) break;

        for (uint16_t blk = 0; blk < SYSCON_TOTAL_BLOCKS; blk++) {
            if (!rl78_read_block(blk, s_block))
                memset(s_block, 0xFF, SYSCON_BLOCK_SIZE);

            for (uint16_t off = 0; off < SYSCON_BLOCK_SIZE; off += 0x80)
                Serial.write(s_block + off, 0x80);
        }
        break;
    }

    // ----------------------------------------------------------
    // CMD_ERASE_BLOCK (0x04)
    // PC sends: [startHi, startLo, endHi, endLo]
    // Flasher replies: one byte per block (0x00 = OK, else error).
    // ----------------------------------------------------------
    case CMD_ERASE_BLOCK: {
        uint8_t p[4];
        if (!usb_read(p, 4)) { Serial.write(RESP_ERR_CMD_LEN); break; }

        uint16_t startBlk = ((uint16_t)p[0] << 8) | p[1];
        uint16_t endBlk   = ((uint16_t)p[2] << 8) | p[3];

        if (!s_inOCDMode) {
            for (uint16_t i = startBlk; i <= endBlk; i++)
                Serial.write(RESP_ERR_CMD_EXEC);
            break;
        }

        for (uint16_t blk = startBlk; blk <= endBlk; blk++)
            Serial.write(rl78_erase_block(blk) ? RESP_OK : RESP_ERR_ERASE);
        break;
    }

    // ----------------------------------------------------------
    // CMD_ERASE_CHIP (0x05)
    // Flasher replies: 0x00 on success, error on failure.
    // ----------------------------------------------------------
    case CMD_ERASE_CHIP: {
        if (!s_inOCDMode) { Serial.write(RESP_ERR_CMD_EXEC); break; }
        Serial.write(rl78_chip_erase() ? RESP_OK : RESP_ERR_ERASE);
        break;
    }

    // ----------------------------------------------------------
    // CMD_WRITE_BLOCK (0x06)
    // PC sends: [blockHi, blockLo]  then  SYSCON_BLOCK_SIZE bytes.
    // Flasher replies: 0x00 or error.
    // ----------------------------------------------------------
    case CMD_WRITE_BLOCK: {
        uint8_t bh[2];
        if (!usb_read(bh, 2)) { Serial.write(RESP_ERR_CMD_LEN); break; }
        uint16_t blk = ((uint16_t)bh[0] << 8) | bh[1];

        if (!usb_read(s_writeBuf, SYSCON_BLOCK_SIZE)) {
            Serial.write(RESP_ERR_CMD_LEN); break;
        }

        if (!s_inOCDMode || blk >= SYSCON_TOTAL_BLOCKS) {
            Serial.write(RESP_ERR_CMD_EXEC); break;
        }

        Serial.write(rl78_write_block(blk, s_writeBuf) ? RESP_OK : RESP_ERR_WRITE);
        break;
    }

    // ----------------------------------------------------------
    // CMD_WRITE_BLOCK_EX (0x07)  --  extended / safe write
    // Identical to CMD_WRITE_BLOCK but auto-erases the target
    // block first if it is not blank.
    // ----------------------------------------------------------
    case CMD_WRITE_BLOCK_EX: {
        uint8_t bh[2];
        if (!usb_read(bh, 2)) { Serial.write(RESP_ERR_CMD_LEN); break; }
        uint16_t blk = ((uint16_t)bh[0] << 8) | bh[1];

        if (!usb_read(s_writeBuf, SYSCON_BLOCK_SIZE)) {
            Serial.write(RESP_ERR_CMD_LEN); break;
        }

        if (!s_inOCDMode || blk >= SYSCON_TOTAL_BLOCKS) {
            Serial.write(RESP_ERR_CMD_EXEC); break;
        }

        if (!rl78_is_blank(blk)) {
            if (!rl78_erase_block(blk)) {
                Serial.write(RESP_ERR_ERASE); break;
            }
        }

        Serial.write(rl78_write_block(blk, s_writeBuf) ? RESP_OK : RESP_ERR_WRITE);
        break;
    }

    // ----------------------------------------------------------
    // CMD_SET_DATA (0x0A)
    // PC sends: [offsetHi, offsetLo, lenHi, lenLo, data...]
    // Loads raw data into the write-staging buffer at the given
    // offset.  Replies 0x00 on success.
    // ----------------------------------------------------------
    case CMD_SET_DATA: {
        uint8_t hdr[4];
        if (!usb_read(hdr, 4)) { Serial.write(RESP_ERR_CMD_LEN); break; }

        uint16_t offset = ((uint16_t)hdr[0] << 8) | hdr[1];
        uint16_t len    = ((uint16_t)hdr[2] << 8) | hdr[3];

        if ((uint32_t)offset + len > SYSCON_BLOCK_SIZE) {
            Serial.write(RESP_ERR_CMD_LEN); break;
        }

        if (!usb_read(s_writeBuf + offset, len)) {
            Serial.write(RESP_ERR_CMD_LEN); break;
        }

        Serial.write(RESP_OK);
        break;
    }

    default:
        break;   // unknown command – ignore
    }
}
