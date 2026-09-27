/*
 * Yaesu VR-5000 LCD Display Replacement
 * STM32F407 + ILI9488 SPI TFT, 480 x 320 landscape
 *
 * Author:
 *   Michal Krumnikl
 *
 * AI-assisted development:
 *   OpenAI ChatGPT
 *   Model: GPT-5.6 Sol
 *
 * Reference implementation and reverse-engineering work:
 *   Kakiralime
 *   https://www.youtube.com/@kakiralime
 *
 * This firmware replaces the original Yaesu VR-5000 LCD with an ILI9488
 * TFT display driven by an STM32F407. Parts of the LCD protocol mapping and
 * display reconstruction were developed with reference to Kakiralime's
 * VR-5000 work, while this implementation uses its own STM32/Arduino and
 * SPI-TFT architecture.
 *
 * Serial diagnostics: 230400 baud
 */

#include <SPI.h>
#include <TFT_eSPI.h>

TFT_eSPI tft = TFT_eSPI();


// =============================================================================
// Options
// =============================================================================

#define SERIAL_DEBUG        1
#define RIGHT_DEBUG_RAW_RAM 1
#define TFT_STARTUP_TEST    0

//#define DEBUG_DIGITS 1


// =============================================================================
// Protocol
// =============================================================================

#define HSTEP 16

#define STATE_INIT 0
#define STATE_CMD  1
#define STATE_DATA 2

#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))


// =============================================================================
// Ring buffer
// =============================================================================

#define RING_SIZE 32768UL
#define RING_MASK (RING_SIZE - 1UL)

static_assert(
    (RING_SIZE & (RING_SIZE - 1UL)) == 0,
    "RING_SIZE must be a power of two"
);

volatile uint32_t ring_head = 0;
volatile uint32_t ring_tail = 0;

volatile uint32_t ring_overflow = 0;
volatile uint32_t ring_high_water = 0;

volatile uint16_t ring_data[RING_SIZE];


// =============================================================================
// Existing LCD labels - kept on the already proven decoder
// =============================================================================

struct sLcdLabels
{
    uint16_t bank_id;
    uint16_t pos_id;
    uint16_t bit_id;

    char text[6];

    uint16_t posx;
    uint16_t posy;

    uint16_t fg_color;
    uint16_t bg_color;
};


const sLcdLabels LcdLabels[] =
{
    { 4, 0, 9,   "F",     3,   2, TFT_BLACK, TFT_WHITE },
    { 4, 0, 0xA, "BUSY", 33,   2, TFT_BLACK, TFT_GREEN },

    { 4, 2, 0xD, "ATT",  148,  2, TFT_BLACK, TFT_YELLOW },
    { 4, 3, 2,   "NB",   184,  2, TFT_WHITE, TFT_BLACK },
    { 2, 5, 1,   "STEP", 230,  2, TFT_WHITE, TFT_BLACK },

    { 4, 7, 5,   "HOLD", 430,  2, TFT_WHITE, TFT_BLACK },

    { 2, 0, 9,   "LOCK",   3, 23, TFT_BLACK, TFT_RED },

    { 2, 4, 4,   "AUTO",  230, 23, TFT_WHITE, TFT_BLACK },
    { 2, 5, 0,   "K",     346, 23, TFT_WHITE, TFT_BLACK },
    { 2, 5, 1,   "Hz",    358, 23, TFT_WHITE, TFT_BLACK },
    { 2, 4, 0xE, "PAUSE", 385, 23, TFT_WHITE, TFT_BLACK },

    { 2, 0, 4,   "LSB",   3,   43, TFT_WHITE, TFT_BLACK },
    { 2, 0, 0xF, "USB",   45,  43, TFT_WHITE, TFT_BLACK },
    { 2, 1, 8,   "CW",    88,  43, TFT_WHITE, TFT_BLACK },
    { 2, 2, 2,   "W",     124, 43, TFT_WHITE, TFT_BLACK },
    { 2, 2, 7,   "AM",    143, 43, TFT_WHITE, TFT_BLACK },
    { 2, 2, 0xD, "-N",    174, 43, TFT_WHITE, TFT_BLACK },
    { 2, 3, 6,   "W",     205, 43, TFT_WHITE, TFT_BLACK },
    { 2, 3, 0xA, "FM",    224, 43, TFT_WHITE, TFT_BLACK },
    { 2, 3, 0xA, "-N",    255, 43, TFT_WHITE, TFT_BLACK }
};


// =============================================================================
// Existing STEP segmented display - kept exactly on the proven decoder
// =============================================================================

struct sLcd7Digits
{
    uint16_t bank_id;
    uint16_t pos_id;
    uint16_t bit_id;

    uint16_t posx;
    uint16_t posy;

    uint16_t w;
    uint16_t h;
};


const sLcd7Digits Lcd7Digits[] =
{
    // STEP digit 1
    {4, 4, 5,   282,    2 + 3,  3, 13},
    {4, 4, 6,   282+3,  2 + 16, 11, 3},
    {4, 4, 7,   282+14, 2 + 3,  3, 13},
    {4, 5, 8,   282+3,  2,      11, 3},
    {2, 4, 6,   282+3,  2 + 32, 11, 3},
    {2, 4, 7,   282+14, 2 + 19, 3, 13},
    {2, 4, 5,   282,    2 + 19, 3, 13},

    {2, 4, 8,   282+18, 2 + 34, 3, 3},

    // STEP digit 2
    {4, 4, 9,   304,    2 + 3,  3, 13},
    {4, 4, 0xA, 304+3,  2 + 16, 11, 3},
    {4, 4, 0xB, 304+14, 2 + 3,  3, 13},
    {4, 5, 1,   304+3,  2,      11, 3},
    {2, 4, 0xA, 304+3,  2 + 32, 11, 3},
    {2, 4, 0xB, 304+14, 2 + 19, 3, 13},
    {2, 4, 9,   304,    2 + 19, 3, 13},

    {2, 4, 0xC, 304+18, 2 + 34, 3, 3},

    // STEP digit 3
    {4, 5, 0,   326,    2 + 3,  3, 13},
    {4, 4, 0xE, 326+3,  2 + 16, 11, 3},
    {4, 4, 0xF, 326+14, 2 + 3,  3, 13},
    {4, 5, 0,   326+3,  2,      11, 3},
    {4, 4, 0xD, 326+3,  2 + 32, 11, 3},
    {2, 4, 0xF, 326+14, 2 + 19, 3, 13},
    {2, 4, 0xD, 326,    2 + 19, 3, 13}
};


#ifdef DEBUG_DIGITS

uint8_t tmp_bb2[16 * 8];
uint8_t tmp_bb4[16 * 8];

#endif


/*
 * Small layout trim:
 * - move BANK / CH area a few pixels to the right,
 * - move the BANK text label slightly upward so the bottom of 'B'
 *   is no longer visually clipped.
 */
static const int16_t RIGHT_BANK_CH_SHIFT_X = 4;

static const int16_t BANK_LABEL_X = 360;
static const int16_t BANK_LABEL_Y = 53;

static const int16_t CH_LABEL_X = 466;
static const int16_t CH_LABEL_Y = 121;

static const int16_t BANK_B1_X = 440 + RIGHT_BANK_CH_SHIFT_X;  // right digit
static const int16_t BANK_B2_X = 412 + RIGHT_BANK_CH_SHIFT_X;  // left digit
static const int16_t BANK_Y    = 46;

static const int16_t CH_C1_X = 442 + RIGHT_BANK_CH_SHIFT_X;    // right character
static const int16_t CH_C2_X = 415 + RIGHT_BANK_CH_SHIFT_X;    // left character
static const int16_t CH_Y    = 93;



// =============================================================================
// NEW: isolated right-side display decoder
//
// The reference implementation reconstructs pix_buff_A rows 0..7 from
// LCD page command BB1.  Therefore BANK/CH is decoded ONLY from BB1 RAM
// writes and cannot interfere with the proven STEP decoder.
// =============================================================================

struct sRightLabel
{
    uint8_t address;
    uint8_t mask;

    const char *text;

    int16_t x;
    int16_t y;

    uint8_t text_size;
};


const sRightLabel RightLabels[] =
{
    // pix_buff_A[0][95]
    {0x5F, 0x80, "DELAY", 361, 2,   2},

    // pix_buff_A[2..6][95]
    {0x5F, 0x20, "BANK",  BANK_LABEL_X, BANK_LABEL_Y,  2},
    {0x5F, 0x10, "LINK",  375, 73,  2},
    {0x5F, 0x08, "SKIP>", 369, 99,  2},
    {0x5F, 0x04, "SEL>",  375, 115, 2},
    {0x5F, 0x02, "PRI>",  374, 131, 2},

    // pix_buff_A[1][117]
    {0x75, 0x40, "CH",    CH_LABEL_X, CH_LABEL_Y, 1}
};


struct sRightSegment
{
    uint8_t address;
    uint8_t mask;

    int16_t x;
    int16_t y;

    uint8_t w;
    uint8_t h;
};



const sRightSegment RightSegments[] =
{
    // =========================================================================
    // BANK B1 - right digit
    // =========================================================================

    {0x6E, 0x80, BANK_B1_X,      BANK_Y + 3,  15, 3 },  // a
    {0x74, 0x40, BANK_B1_X + 15, BANK_Y + 6,   3, 15},  // b
    {0x74, 0x10, BANK_B1_X + 15, BANK_Y + 24,  3, 15},  // c
    {0x6E, 0x10, BANK_B1_X,      BANK_Y + 39, 15, 3 },  // d
    {0x6E, 0x20, BANK_B1_X - 3,  BANK_Y + 24,  3, 15},  // e
    {0x6E, 0x40, BANK_B1_X - 3,  BANK_Y + 6,   3, 15},  // f
    {0x74, 0x20, BANK_B1_X,      BANK_Y + 21, 15, 3 },  // g

    // =========================================================================
    // BANK B2 - left digit
    // =========================================================================

    {0x61, 0x80, BANK_B2_X,      BANK_Y + 3,  15, 3 },  // a
    {0x6D, 0x40, BANK_B2_X + 15, BANK_Y + 6,   3, 15},  // b
    {0x6D, 0x10, BANK_B2_X + 15, BANK_Y + 24,  3, 15},  // c
    {0x61, 0x10, BANK_B2_X,      BANK_Y + 39, 15, 3 },  // d
    {0x61, 0x20, BANK_B2_X - 3,  BANK_Y + 24,  3, 15},  // e
    {0x61, 0x40, BANK_B2_X - 3,  BANK_Y + 6,   3, 15},  // f
    {0x6D, 0x20, BANK_B2_X,      BANK_Y + 21, 15, 3 },  // g

    // =========================================================================
    // CH C1 - right multi-segment character
    // =========================================================================

    {0x74, 0x08, CH_C1_X,      CH_Y + 2,  15, 3 },  // a
    {0x73, 0x08, CH_C1_X + 15, CH_Y + 5,   3, 15},  // b
    {0x72, 0x08, CH_C1_X + 15, CH_Y + 23,  3, 15},  // c
    {0x70, 0x08, CH_C1_X,      CH_Y + 38, 15, 3 },  // d
    {0x6F, 0x08, CH_C1_X - 3,  CH_Y + 23,  3, 15},  // e
    {0x6E, 0x08, CH_C1_X - 3,  CH_Y + 5,   3, 15},  // f

    {0x6E, 0x02, CH_C1_X + 8, CH_Y + 20, 7, 3},     // g1
    {0x72, 0x02, CH_C1_X,     CH_Y + 20, 7, 3},     // g2

    // j
    {0x73, 0x02, CH_C1_X + 11, CH_Y + 7,  3, 3},
    {0x73, 0x02, CH_C1_X + 10, CH_Y + 10, 3, 3},
    {0x73, 0x02, CH_C1_X + 9,  CH_Y + 13, 3, 3},
    {0x73, 0x02, CH_C1_X + 8,  CH_Y + 16, 3, 3},

    // m
    {0x6F, 0x02, CH_C1_X + 5, CH_Y + 24, 3, 3},
    {0x6F, 0x02, CH_C1_X + 4, CH_Y + 27, 3, 3},
    {0x6F, 0x02, CH_C1_X + 3, CH_Y + 30, 3, 3},
    {0x6F, 0x02, CH_C1_X + 2, CH_Y + 33, 3, 3},

    // =========================================================================
    // CH C2 - left multi-segment character
    // =========================================================================

    {0x61, 0x08, CH_C2_X,      CH_Y + 2,  15, 3 },  // a
    {0x6D, 0x08, CH_C2_X + 15, CH_Y + 5,   3, 15},  // b
    {0x6C, 0x08, CH_C2_X + 15, CH_Y + 23,  3, 15},  // c
    {0x6A, 0x08, CH_C2_X,      CH_Y + 38, 15, 3 },  // d
    {0x69, 0x08, CH_C2_X - 3,  CH_Y + 23,  3, 15},  // e
    {0x68, 0x08, CH_C2_X - 3,  CH_Y + 5,   3, 15},  // f

    {0x68, 0x02, CH_C2_X + 8, CH_Y + 20, 7, 3},     // g1
    {0x6C, 0x02, CH_C2_X,     CH_Y + 20, 7, 3},     // g2

    // j
    {0x6D, 0x02, CH_C2_X + 11, CH_Y + 7,  3, 3},
    {0x6D, 0x02, CH_C2_X + 10, CH_Y + 10, 3, 3},
    {0x6D, 0x02, CH_C2_X + 9,  CH_Y + 13, 3, 3},
    {0x6D, 0x02, CH_C2_X + 8,  CH_Y + 16, 3, 3},

    // m
    {0x69, 0x02, CH_C2_X + 5, CH_Y + 24, 3, 3},
    {0x69, 0x02, CH_C2_X + 4, CH_Y + 27, 3, 3},
    {0x69, 0x02, CH_C2_X + 3, CH_Y + 30, 3, 3},
    {0x69, 0x02, CH_C2_X + 2, CH_Y + 33, 3, 3}
};


// =============================================================================
// Display caches
// =============================================================================

int8_t labelState[ARRAY_COUNT(LcdLabels)];
int8_t digitState[ARRAY_COUNT(Lcd7Digits)];

int8_t rightLabelState[ARRAY_COUNT(RightLabels)];
int8_t rightSegmentState[ARRAY_COUNT(RightSegments)];


// =============================================================================
// Page-1 LCD RAM cache used ONLY for BANK/CH
// =============================================================================

uint8_t lcdPage1Ram[160];
bool    lcdPage1Valid[160];

bool     rightRamActive = false;
uint16_t rightRamBaseAddress = 0;
uint16_t rightRamOffset = 0;
bool     rightRamPacketTouched = false;

bool rightDebugDirty = false;


// =============================================================================
// Graphics cache
// =============================================================================

#define MAX_DISPLAY_COLUMNS 256

enum DisplayRegion : uint8_t
{
    REGION_BB0_136 = 0,
    REGION_BB1_60,
    REGION_BB2_263,
    REGION_BB3_192,
    REGION_BB3_200,

    REGION_COUNT
};

uint16_t columnState[REGION_COUNT][MAX_DISPLAY_COLUMNS];


// =============================================================================
// Statistics
// =============================================================================

volatile uint32_t renderColumnRequests = 0;
volatile uint32_t renderColumnsSkipped = 0;

volatile uint32_t renderColumnsFull = 0;
volatile uint32_t renderColumnsDelta = 0;

volatile uint32_t renderChangedBits = 0;
volatile uint32_t renderRects = 0;

volatile uint32_t renderLabels = 0;
volatile uint32_t renderLabelsSkipped = 0;

volatile uint32_t renderDigits = 0;
volatile uint32_t renderDigitsSkipped = 0;

volatile uint32_t renderRightLabels = 0;
volatile uint32_t renderRightLabelsSkipped = 0;

volatile uint32_t renderRightSegments = 0;
volatile uint32_t renderRightSegmentsSkipped = 0;

volatile uint32_t parserErrors = 0;
volatile uint32_t packetsEnded = 0;
volatile uint32_t ignoredPackets = 0;

volatile uint32_t rightRamPackets = 0;
volatile uint32_t rightRamBytes = 0;
volatile uint32_t rightRamCommits = 0;


// =============================================================================
// Packed graphics renderer
// =============================================================================

#define COLUMN_WIDTH       3
#define COLUMN_MAX_HEIGHT 71
#define FULL_COLUMN_THRESHOLD 7

static uint16_t columnBuffer[
    COLUMN_WIDTH * COLUMN_MAX_HEIGHT
];


// =============================================================================
// ISR
// =============================================================================

extern "C"
{

void EXTI0_IRQHandler(void)
{
    /*
     * Capture data FIRST.
     *
     * RISING proved substantially more reliable than FALLING on this unit.
     */
    uint16_t sample =
        (uint16_t)GPIOD->IDR;


    __HAL_GPIO_EXTI_CLEAR_IT(
        GPIO_PIN_0
    );


    /*
     * Preserve the already proven A0 event mechanism.
     */
    if (__HAL_GPIO_EXTI_GET_IT(GPIO_PIN_2) != RESET)
    {
        __HAL_GPIO_EXTI_CLEAR_IT(
            GPIO_PIN_2
        );

        sample |=
            0x1000;
    }


    const uint32_t head =
        ring_head;

    const uint32_t tail =
        ring_tail;

    const uint32_t used =
        head - tail;


    if (used < RING_SIZE)
    {
        ring_data[
            head & RING_MASK
        ] = sample;


        ring_head =
            head + 1;


        const uint32_t newUsed =
            used + 1;


        if (newUsed >
            ring_high_water)
        {
            ring_high_water =
                newUsed;
        }
    }
    else
    {
        ring_overflow++;
    }
}


void EXTI2_IRQHandler(void)
{
    __HAL_GPIO_EXTI_CLEAR_IT(
        GPIO_PIN_2
    );
}

}


// =============================================================================
// Ring consumer
// =============================================================================

inline bool removeFromRing(
    uint16_t &value)
{
    const uint32_t tail =
        ring_tail;


    if (tail ==
        ring_head)
    {
        return false;
    }


    value =
        ring_data[
            tail & RING_MASK
        ];


    ring_tail =
        tail + 1;


    return true;
}


// =============================================================================
// Parser state
// =============================================================================

uint16_t cmd[8];

uint8_t cmd_idx = 0;

uint16_t data_idx = 0;

uint8_t state =
    STATE_INIT;

uint16_t posx = 0;


// =============================================================================
// Passive BB1 BANK/CH probe
//
// Diagnostic only.  No extra IRQ, no TFT rendering, no change to parser state.
// It records changed bytes from BB1 packets in address range 0x50..0x7F.
// =============================================================================

#define PROBE_ADDR_FIRST 0x50
#define PROBE_ADDR_LAST  0x7F

struct ProbeEvent
{
    uint8_t address;
    uint8_t value;
    uint8_t oldValue;
    uint8_t header3;
};

#define PROBE_EVENT_RING_SIZE 256
#define PROBE_EVENT_RING_MASK (PROBE_EVENT_RING_SIZE - 1)

ProbeEvent probeEvents[PROBE_EVENT_RING_SIZE];

uint16_t probeEventHead = 0;
uint16_t probeEventTail = 0;

uint32_t probeEventOverflow = 0;
uint32_t probeWritesSeen = 0;
uint32_t probeChangesSeen = 0;

uint8_t probeValue[PROBE_ADDR_LAST - PROBE_ADDR_FIRST + 1];
bool    probeValid[PROBE_ADDR_LAST - PROBE_ADDR_FIRST + 1];

/*
 * The VR-5000 updates individual segment bits in a sequence.  Treating the
 * latest byte as complete LCD RAM therefore loses previously written
 * segments.  Collect all observed bits during a short time window instead.
 */
#define PROBE_WINDOW_MS 80UL

uint8_t probeWindowOr[PROBE_ADDR_LAST - PROBE_ADDR_FIRST + 1];
bool probeWindowHadData = false;
uint32_t probeWindowStartMs = 0;
uint32_t probeWindowNumber = 0;

uint16_t probeLastBankCandidate = 0xFFFF;
uint8_t probeBankCandidateRepeats = 0;
uint16_t probeStableBank = 0xFFFF;

/*
 * The valid BANK pattern occurs as one short burst and is then followed by
 * zero-only windows, so it must be latched immediately.
 */
bool probeBankRenderDirty = false;
uint16_t probeBankRendered = 0xFFFF;

volatile uint32_t probeBankLatches = 0;
volatile uint32_t probeBankRenders = 0;


/*
 * CH is a pair of 10-segment characters:
 * bits 0..5 = a..f
 * bit 6     = g1
 * bit 7     = g2
 * bit 8     = j
 * bit 9     = m
 *
 * Keep the raw segment masks.  No lossy conversion to ordinary 7-segment
 * digits is performed.
 */
uint16_t probeStableChLeft = 0xFFFF;
uint16_t probeStableChRight = 0xFFFF;

bool probeChRenderDirty = false;

volatile uint32_t probeChLatches = 0;
volatile uint32_t probeChRenders = 0;


bool     probePacketActive = false;
uint16_t probeBaseAddress = 0;
uint16_t probeOffset = 0;
uint8_t  probeHeader3 = 0;


inline void probeQueueEvent(
    uint8_t address,
    uint8_t value,
    uint8_t oldValue,
    uint8_t header3)
{
    const uint16_t used =
        (uint16_t)(probeEventHead - probeEventTail);

    if (used >= PROBE_EVENT_RING_SIZE)
    {
        probeEventOverflow++;
        return;
    }

    ProbeEvent &e =
        probeEvents[probeEventHead & PROBE_EVENT_RING_MASK];

    e.address = address;
    e.value = value;
    e.oldValue = oldValue;
    e.header3 = header3;

    probeEventHead++;
}


inline void probeStoreByte(
    uint16_t address,
    uint8_t value)
{
    probeWritesSeen++;

    if (address < PROBE_ADDR_FIRST ||
        address > PROBE_ADDR_LAST)
    {
        return;
    }

    const uint8_t idx =
        (uint8_t)(address - PROBE_ADDR_FIRST);


    /*
     * 0xEE is the LCD END command.  Due to the software A0 event marker it can
     * occasionally arrive with the DATA marker set; never let it contaminate
     * a segment window.
     */
    if (value != 0xEE)
    {
        probeWindowOr[idx] |= value;
        probeWindowHadData = true;
    }


    const uint8_t oldValue =
        probeValid[idx] ? probeValue[idx] : 0xFF;

    if (!probeValid[idx] ||
        oldValue != value)
    {
        probeValid[idx] = true;
        probeValue[idx] = value;
        probeChangesSeen++;

        /*
         * Individual transitions are intentionally not queued anymore.
         * The temporal window summary below is much more useful and keeps
         * Serial traffic low.
         */
    }
}


inline void probeBeginPacket()
{
    probePacketActive = false;
    probeOffset = 0;

    if (cmd_idx != 3 ||
        cmd[0] != 0x0BB1)
    {
        return;
    }

    probeBaseAddress =
        ((cmd[1] & 0x000F) << 4) |
         (cmd[2] & 0x000F);

    probeHeader3 =
        (uint8_t)(cmd[3] & 0x00FF);

    probePacketActive = true;

    probeStoreByte(
        probeBaseAddress,
        (uint8_t)(cmd[4] & 0x00FF)
    );
}


inline void probeContinuePacket(
    uint16_t c)
{
    if (!probePacketActive)
    {
        return;
    }

    if ((c & 0x1000) == 0)
    {
        return;
    }

    probeOffset++;

    probeStoreByte(
        probeBaseAddress + probeOffset,
        (uint8_t)(c & 0x00FF)
    );
}


inline void probeEndPacket()
{
    probePacketActive = false;
    probeOffset = 0;
}



// =============================================================================
// Drawing helper
// =============================================================================

inline void mFillRect(
    int16_t x,
    int16_t y,
    uint16_t w,
    uint16_t h,
    uint16_t color)
{
    tft.fillRect(
        x,
        y,
        w,
        h,
        color
    );
}


// =============================================================================
// Proven original indicator decoder
//
// Do not use BANK/CH RAM here.  This is deliberately kept independent.
// =============================================================================

inline void processIndicators()
{
    if ((cmd[0] != 0x0BB4 &&
         cmd[0] != 0x0BB2) ||
        cmd_idx != 3)
    {
        return;
    }


    // -------------------------------------------------------------------------
    // Existing text labels
    // -------------------------------------------------------------------------

    for (uint16_t i = 0;
         i < ARRAY_COUNT(LcdLabels);
         i++)
    {
        if (((cmd[0] & 0x000F) ==
             LcdLabels[i].bank_id) &&

            ((cmd[1] & 0x000F) ==
             LcdLabels[i].pos_id) &&

            ((cmd[2] & 0x000F) ==
             LcdLabels[i].bit_id))
        {
            const uint8_t newState =
                ((cmd[4] & 0x0001) != 0)
                    ? 1
                    : 0;


            if (labelState[i] ==
                (int8_t)newState)
            {
                renderLabelsSkipped++;

                continue;
            }


            labelState[i] =
                newState;


            tft.setTextFont(1);
            tft.setTextSize(2);

            tft.setCursor(
                LcdLabels[i].posx,
                LcdLabels[i].posy
            );


            if (newState)
            {
                tft.setTextColor(
                    LcdLabels[i].fg_color,
                    LcdLabels[i].bg_color
                );
            }
            else
            {
                /*
                 * Preserve the previously working behaviour.
                 */
                tft.setTextColor(
                    0x0000,
                    0x0001
                );
            }


            tft.print(
                LcdLabels[i].text
            );


            renderLabels++;
        }
    }


    // -------------------------------------------------------------------------
    // Existing STEP segments
    // -------------------------------------------------------------------------

    for (uint16_t i = 0;
         i < ARRAY_COUNT(Lcd7Digits);
         i++)
    {
        if (((cmd[0] & 0x000F) ==
             Lcd7Digits[i].bank_id) &&

            ((cmd[1] & 0x000F) ==
             Lcd7Digits[i].pos_id) &&

            ((cmd[2] & 0x000F) ==
             Lcd7Digits[i].bit_id))
        {
            const uint8_t newState =
                ((cmd[4] & 0x0001) != 0)
                    ? 1
                    : 0;


            if (digitState[i] ==
                (int8_t)newState)
            {
                renderDigitsSkipped++;

                continue;
            }


            digitState[i] =
                newState;


            mFillRect(
                Lcd7Digits[i].posx,
                Lcd7Digits[i].posy,

                Lcd7Digits[i].w,
                Lcd7Digits[i].h,

                newState
                    ? TFT_WHITE
                    : TFT_BLACK
            );


            renderDigits++;
        }
    }


#ifdef DEBUG_DIGITS

    if (cmd[0] ==
        0x0BB2)
    {
        tmp_bb2[
            ((cmd[1] & 0x000F) * 16 +
             (cmd[2] & 0x000F))
        ] = cmd[4];
    }


    if (cmd[0] ==
        0x0BB4)
    {
        tmp_bb4[
            ((cmd[1] & 0x000F) * 16 +
             (cmd[2] & 0x000F))
        ] = cmd[4];
    }

#endif
}


// =============================================================================
// BANK / CH RAM helpers
// =============================================================================

inline bool isRightRelevantAddress(
    uint16_t address)
{
    /*
     * All currently known BANK/CH elements are in this compact range.
     */
    return (
        address >= 0x5F &&
        address <= 0x75
    );
}


inline void storeRightRamByte(
    uint16_t address,
    uint8_t value)
{
    if (address >= 160)
    {
        return;
    }


    const bool changed =
        (!lcdPage1Valid[address]) ||
        (lcdPage1Ram[address] != value);


    lcdPage1Ram[address] =
        value;

    lcdPage1Valid[address] =
        true;

    rightRamBytes++;


    if (changed &&
        isRightRelevantAddress(address))
    {
        rightRamPacketTouched =
            true;
    }
}


// =============================================================================
// Render BANK/CH only from committed cached LCD RAM
// =============================================================================

void renderRightDisplayFromRam()
{
    // -------------------------------------------------------------------------
    // Text labels
    // -------------------------------------------------------------------------

    for (uint16_t i = 0;
         i < ARRAY_COUNT(RightLabels);
         i++)
    {
        const uint8_t address =
            RightLabels[i].address;


        /*
         * Never turn an unknown RAM cell into OFF.
         * Wait until we have actually observed this address.
         */
        if (!lcdPage1Valid[address])
        {
            continue;
        }


        const uint8_t newState =
            (lcdPage1Ram[address] &
             RightLabels[i].mask)
                ? 1
                : 0;


        if (rightLabelState[i] ==
            (int8_t)newState)
        {
            renderRightLabelsSkipped++;

            continue;
        }


        rightLabelState[i] =
            newState;


        tft.setTextFont(1);

        tft.setTextSize(
            RightLabels[i].text_size
        );


        tft.setCursor(
            RightLabels[i].x,
            RightLabels[i].y
        );


        if (newState)
        {
            tft.setTextColor(
                TFT_WHITE,
                TFT_BLACK
            );
        }
        else
        {
            /*
             * All new right-side labels are white-on-black,
             * therefore black-on-black cleanly erases them.
             */
            tft.setTextColor(
                TFT_BLACK,
                TFT_BLACK
            );
        }


        tft.print(
            RightLabels[i].text
        );


        renderRightLabels++;
    }


    // -------------------------------------------------------------------------
    // BANK/CH segments
    // -------------------------------------------------------------------------

    for (uint16_t i = 0;
         i < ARRAY_COUNT(RightSegments);
         i++)
    {
        const uint8_t address =
            RightSegments[i].address;


        if (!lcdPage1Valid[address])
        {
            continue;
        }


        const uint8_t newState =
            (lcdPage1Ram[address] &
             RightSegments[i].mask)
                ? 1
                : 0;


        if (rightSegmentState[i] ==
            (int8_t)newState)
        {
            renderRightSegmentsSkipped++;

            continue;
        }


        rightSegmentState[i] =
            newState;


        mFillRect(
            RightSegments[i].x,
            RightSegments[i].y,

            RightSegments[i].w,
            RightSegments[i].h,

            newState
                ? TFT_WHITE
                : TFT_BLACK
        );


        renderRightSegments++;
    }
}


// =============================================================================
// Start / continue / commit isolated BB1 LCD-RAM packet
// =============================================================================

inline void beginRightRamPacket()
{
    rightRamActive =
        false;

    rightRamPacketTouched =
        false;

    rightRamOffset =
        0;


    /*
     * Reference implementation maps LCD "page 1" to pix_buff_A rows 0..7.
     * BANK and CH are entirely located there.
     *
     * Only accept the explicit LCD RAM write form:
     *
     *   BB1 Bxh Bxl BE0 DATA...
     */
    if (cmd_idx != 3 ||
        cmd[0] != 0x0BB1 ||
        cmd[3] != 0x0BE0)
    {
        return;
    }


    rightRamBaseAddress =
        ((cmd[1] & 0x000F) << 4) |
         (cmd[2] & 0x000F);


    if (rightRamBaseAddress >= 160)
    {
        return;
    }


    rightRamActive =
        true;

    rightRamPackets++;


    /*
     * cmd[4] is the first DATA byte and belongs to baseAddress.
     */
    storeRightRamByte(
        rightRamBaseAddress,
        (uint8_t)(cmd[4] & 0x00FF)
    );
}


inline void continueRightRamPacket(
    uint16_t c)
{
    if (!rightRamActive)
    {
        return;
    }


    /*
     * Only software-marked DATA.
     */
    if ((c & 0x1000) == 0)
    {
        return;
    }


    rightRamOffset++;


    const uint16_t address =
        rightRamBaseAddress +
        rightRamOffset;


    storeRightRamByte(
        address,
        (uint8_t)(c & 0x00FF)
    );
}


inline void commitRightRamPacket()
{
    if (!rightRamActive)
    {
        return;
    }


    if (rightRamPacketTouched)
    {
        /*
         * Render only AFTER the complete packet has been received.
         * This prevents half-updated BANK/CH digits from flickering.
         */
        renderRightDisplayFromRam();

        rightRamCommits++;

        rightDebugDirty =
            true;
    }


    rightRamActive =
        false;

    rightRamPacketTouched =
        false;

    rightRamOffset =
        0;
}


// =============================================================================
// Right-side debug decoding
//
// Seven-segment mask convention:
//   bit 0 a
//   bit 1 b
//   bit 2 c
//   bit 3 d
//   bit 4 e
//   bit 5 f
//   bit 6 g
//
// CH mask:
//   bit 0 a
//   bit 1 b
//   bit 2 c
//   bit 3 d
//   bit 4 e
//   bit 5 f
//   bit 6 g1
//   bit 7 g2
//   bit 8 j
//   bit 9 m
// =============================================================================

inline bool ramKnown(
    uint8_t address)
{
    return
        lcdPage1Valid[address];
}


uint8_t getBankMask(
    bool left,
    bool &known)
{
    uint8_t out = 0;

    known = true;


    if (left)
    {
        known =
            ramKnown(0x61) &&
            ramKnown(0x6D);

        if (!known)
            return 0;


        if (lcdPage1Ram[0x61] & 0x80) out |= (1 << 0); // a
        if (lcdPage1Ram[0x6D] & 0x40) out |= (1 << 1); // b
        if (lcdPage1Ram[0x6D] & 0x10) out |= (1 << 2); // c
        if (lcdPage1Ram[0x61] & 0x10) out |= (1 << 3); // d
        if (lcdPage1Ram[0x61] & 0x20) out |= (1 << 4); // e
        if (lcdPage1Ram[0x61] & 0x40) out |= (1 << 5); // f
        if (lcdPage1Ram[0x6D] & 0x20) out |= (1 << 6); // g
    }
    else
    {
        known =
            ramKnown(0x6E) &&
            ramKnown(0x74);

        if (!known)
            return 0;


        if (lcdPage1Ram[0x6E] & 0x80) out |= (1 << 0); // a
        if (lcdPage1Ram[0x74] & 0x40) out |= (1 << 1); // b
        if (lcdPage1Ram[0x74] & 0x10) out |= (1 << 2); // c
        if (lcdPage1Ram[0x6E] & 0x10) out |= (1 << 3); // d
        if (lcdPage1Ram[0x6E] & 0x20) out |= (1 << 4); // e
        if (lcdPage1Ram[0x6E] & 0x40) out |= (1 << 5); // f
        if (lcdPage1Ram[0x74] & 0x20) out |= (1 << 6); // g
    }


    return out;
}


uint16_t getChMask(
    bool left,
    bool &known)
{
    uint16_t out = 0;

    known = true;


    if (left)
    {
        const uint8_t addresses[] =
        {
            0x61,
            0x68,
            0x69,
            0x6A,
            0x6C,
            0x6D
        };


        for (uint8_t i = 0;
             i < ARRAY_COUNT(addresses);
             i++)
        {
            if (!ramKnown(addresses[i]))
            {
                known = false;
                return 0;
            }
        }


        if (lcdPage1Ram[0x61] & 0x08) out |= (1 << 0); // a
        if (lcdPage1Ram[0x6D] & 0x08) out |= (1 << 1); // b
        if (lcdPage1Ram[0x6C] & 0x08) out |= (1 << 2); // c
        if (lcdPage1Ram[0x6A] & 0x08) out |= (1 << 3); // d
        if (lcdPage1Ram[0x69] & 0x08) out |= (1 << 4); // e
        if (lcdPage1Ram[0x68] & 0x08) out |= (1 << 5); // f

        if (lcdPage1Ram[0x68] & 0x02) out |= (1 << 6); // g1
        if (lcdPage1Ram[0x6C] & 0x02) out |= (1 << 7); // g2
        if (lcdPage1Ram[0x6D] & 0x02) out |= (1 << 8); // j
        if (lcdPage1Ram[0x69] & 0x02) out |= (1 << 9); // m
    }
    else
    {
        const uint8_t addresses[] =
        {
            0x6E,
            0x6F,
            0x70,
            0x72,
            0x73,
            0x74
        };


        for (uint8_t i = 0;
             i < ARRAY_COUNT(addresses);
             i++)
        {
            if (!ramKnown(addresses[i]))
            {
                known = false;
                return 0;
            }
        }


        if (lcdPage1Ram[0x74] & 0x08) out |= (1 << 0); // a
        if (lcdPage1Ram[0x73] & 0x08) out |= (1 << 1); // b
        if (lcdPage1Ram[0x72] & 0x08) out |= (1 << 2); // c
        if (lcdPage1Ram[0x70] & 0x08) out |= (1 << 3); // d
        if (lcdPage1Ram[0x6F] & 0x08) out |= (1 << 4); // e
        if (lcdPage1Ram[0x6E] & 0x08) out |= (1 << 5); // f

        if (lcdPage1Ram[0x6E] & 0x02) out |= (1 << 6); // g1
        if (lcdPage1Ram[0x72] & 0x02) out |= (1 << 7); // g2
        if (lcdPage1Ram[0x73] & 0x02) out |= (1 << 8); // j
        if (lcdPage1Ram[0x6F] & 0x02) out |= (1 << 9); // m
    }


    return out;
}


char decode7Segment(
    uint8_t mask)
{
    switch (mask)
    {
        case 0x3F: return '0';
        case 0x06: return '1';
        case 0x5B: return '2';
        case 0x4F: return '3';
        case 0x66: return '4';
        case 0x6D: return '5';
        case 0x7D: return '6';
        case 0x07: return '7';
        case 0x7F: return '8';
        case 0x6F: return '9';

        case 0x00: return ' ';

        default:
            return '?';
    }
}


#ifdef SERIAL_DEBUG

void printHex2(
    uint8_t value)
{
    if (value < 0x10)
    {
        Serial.print('0');
    }

    Serial.print(
        value,
        HEX
    );
}


void printHex3(
    uint16_t value)
{
    value &=
        0x03FF;


    if (value < 0x100)
        Serial.print('0');

    if (value < 0x10)
        Serial.print('0');


    Serial.print(
        value,
        HEX
    );
}


void printRamCell(
    uint8_t address)
{
    if (!lcdPage1Valid[address])
    {
        Serial.print("--");

        return;
    }


    printHex2(
        lcdPage1Ram[address]
    );
}


void printRightDebug()
{
    if (!rightDebugDirty)
    {
        return;
    }


    rightDebugDirty =
        false;


    bool bankLeftKnown;
    bool bankRightKnown;

    const uint8_t bankLeft =
        getBankMask(
            true,
            bankLeftKnown
        );

    const uint8_t bankRight =
        getBankMask(
            false,
            bankRightKnown
        );


    bool chLeftKnown;
    bool chRightKnown;

    const uint16_t chLeft =
        getChMask(
            true,
            chLeftKnown
        );

    const uint16_t chRight =
        getChMask(
            false,
            chRightKnown
        );


    Serial.print(
        "RIGHT BANK="
    );


    if (bankLeftKnown)
    {
        Serial.print(
            decode7Segment(bankLeft)
        );
    }
    else
    {
        Serial.print('?');
    }


    if (bankRightKnown)
    {
        Serial.print(
            decode7Segment(bankRight)
        );
    }
    else
    {
        Serial.print('?');
    }


    Serial.print(
        " [L="
    );

    if (bankLeftKnown)
    {
        printHex2(
            bankLeft
        );
    }
    else
    {
        Serial.print("--");
    }


    Serial.print(
        " R="
    );

    if (bankRightKnown)
    {
        printHex2(
            bankRight
        );
    }
    else
    {
        Serial.print("--");
    }


    Serial.print(
        "] CH[L="
    );

    if (chLeftKnown)
    {
        printHex3(
            chLeft
        );
    }
    else
    {
        Serial.print("---");
    }


    Serial.print(
        " R="
    );

    if (chRightKnown)
    {
        printHex3(
            chRight
        );
    }
    else
    {
        Serial.print("---");
    }


    Serial.print(']');


#if RIGHT_DEBUG_RAW_RAM

    Serial.print(
        " RAM "
    );


    const uint8_t addresses[] =
    {
        0x5F,
        0x61,

        0x68,
        0x69,
        0x6A,

        0x6C,
        0x6D,
        0x6E,
        0x6F,
        0x70,

        0x72,
        0x73,
        0x74,
        0x75
    };


    for (uint8_t i = 0;
         i < ARRAY_COUNT(addresses);
         i++)
    {
        Serial.print(' ');

        printHex2(
            addresses[i]
        );

        Serial.print('=');

        printRamCell(
            addresses[i]
        );
    }

#endif


    Serial.println();
}

#endif


// =============================================================================
// Cache initialization
// =============================================================================

void invalidateDisplayCache()
{
    for (uint8_t region = 0;
         region < REGION_COUNT;
         region++)
    {
        for (uint16_t x = 0;
             x < MAX_DISPLAY_COLUMNS;
             x++)
        {
            columnState[
                region
            ][x] =
                0xFFFF;
        }
    }


    for (uint16_t i = 0;
         i < ARRAY_COUNT(LcdLabels);
         i++)
    {
        labelState[i] =
            -1;
    }


    for (uint16_t i = 0;
         i < ARRAY_COUNT(Lcd7Digits);
         i++)
    {
        digitState[i] =
            -1;
    }


    for (uint16_t i = 0;
         i < ARRAY_COUNT(RightLabels);
         i++)
    {
        rightLabelState[i] =
            -1;
    }


    for (uint16_t i = 0;
         i < ARRAY_COUNT(RightSegments);
         i++)
    {
        rightSegmentState[i] =
            -1;
    }


    for (uint16_t i = 0;
         i < ARRAY_COUNT(lcdPage1Ram);
         i++)
    {
        lcdPage1Ram[i] =
            0;

        lcdPage1Valid[i] =
            false;
    }
}


// =============================================================================
// Popcount
// =============================================================================

inline uint8_t popcount8(
    uint8_t value)
{
#if defined(__GNUC__)

    return
        (uint8_t)__builtin_popcount(
            (unsigned)value
        );

#else

    uint8_t count = 0;


    while (value)
    {
        count +=
            value & 1;

        value >>=
            1;
    }


    return count;

#endif
}


// =============================================================================
// Protocol helpers
// =============================================================================

inline bool isRenderedCommand(
    uint16_t c)
{
    return (
        c == 0x0BB0 ||
        c == 0x0BB1 ||
        c == 0x0BB2 ||
        c == 0x0BB3 ||
        c == 0x0BB4
    );
}


inline void resetParser()
{
    state =
        STATE_INIT;

    cmd_idx = 0;

    data_idx = 0;

    posx = 0;


    /*
     * If parser recovery happens without BEE, discard only the incomplete
     * new BANK/CH RAM packet.  Already committed RAM remains intact.
     */
    rightRamActive =
        false;

    rightRamPacketTouched =
        false;

    rightRamOffset =
        0;
}


inline void startNewCommand(
    uint16_t c)
{
    for (uint8_t i = 0;
         i < ARRAY_COUNT(cmd);
         i++)
    {
        cmd[i] =
            0;
    }


    cmd[0] =
        c;

    cmd_idx =
        0;

    data_idx =
        0;

    posx =
        0;

    state =
        STATE_CMD;
}


// =============================================================================
// Full packed-column renderer
// =============================================================================

inline void drawPackedColumnFull(
    uint16_t logicalX,
    uint16_t screenY,
    uint8_t value,
    uint8_t bitCount,
    uint8_t repeat,
    uint8_t blockHeight,
    uint8_t pitch)
{
    const uint8_t rowCount =
        bitCount *
        repeat;


    const uint16_t height =
        ((uint16_t)rowCount - 1U) *
        pitch +
        blockHeight;


    if (height >
        COLUMN_MAX_HEIGHT)
    {
        return;
    }


    const uint16_t pixelCount =
        COLUMN_WIDTH *
        height;


    for (uint16_t i = 0;
         i < pixelCount;
         i++)
    {
        columnBuffer[i] =
            TFT_BLACK;
    }


    for (uint8_t bit = 0;
         bit < bitCount;
         bit++)
    {
        const uint8_t mask =
            (uint8_t)(
                0x80u >> bit
            );


        const uint16_t color =
            (value & mask)
                ? TFT_WHITE
                : TFT_BLACK;


        for (uint8_t rep = 0;
             rep < repeat;
             rep++)
        {
            const uint8_t graphicalRow =
                bit *
                repeat +
                rep;


            const uint16_t py =
                (uint16_t)graphicalRow *
                pitch;


            for (uint8_t yy = 0;
                 yy < blockHeight;
                 yy++)
            {
                uint16_t *dst =
                    &columnBuffer[
                        (py + yy) *
                        COLUMN_WIDTH
                    ];


                dst[0] = color;
                dst[1] = color;
                dst[2] = color;
            }
        }
    }


    tft.pushImage(
        logicalX * 4,
        screenY,

        COLUMN_WIDTH,
        height,

        columnBuffer
    );
}


// =============================================================================
// BB3 overlapping cache handling
// =============================================================================

inline void invalidateOverlappingRegion(
    uint8_t region,
    uint16_t logicalX)
{
    if (region ==
        REGION_BB3_192)
    {
        columnState[
            REGION_BB3_200
        ][logicalX] =
            0xFFFF;
    }

    else if (region ==
             REGION_BB3_200)
    {
        columnState[
            REGION_BB3_192
        ][logicalX] =
            0xFFFF;
    }
}


// =============================================================================
// Delta renderer
// =============================================================================

inline void drawPackedColumnDelta(
    uint8_t region,
    uint16_t logicalX,
    uint16_t screenY,
    uint16_t rawData,
    uint8_t bitCount,
    uint8_t repeat,
    uint8_t blockHeight,
    uint8_t pitch)
{
    renderColumnRequests++;


    if (region >=
        REGION_COUNT)
    {
        return;
    }


    if (logicalX >=
        MAX_DISPLAY_COLUMNS)
    {
        return;
    }


    const uint8_t newValue =
        (uint8_t)(
            rawData &
            0xFF
        );


    const uint16_t cached =
        columnState[
            region
        ][logicalX];


    uint8_t changed;


    if (cached ==
        0xFFFF)
    {
        changed =
            0xFF;
    }
    else
    {
        changed =
            (uint8_t)cached ^
            newValue;
    }


    if (changed == 0)
    {
        renderColumnsSkipped++;

        return;
    }


    const uint8_t changedBits =
        popcount8(
            changed
        );


    renderChangedBits +=
        changedBits;


    if ((cached == 0xFFFF) ||
        (changedBits >=
         FULL_COLUMN_THRESHOLD))
    {
        drawPackedColumnFull(
            logicalX,
            screenY,

            newValue,

            bitCount,
            repeat,

            blockHeight,
            pitch
        );


        renderColumnsFull++;
    }
    else
    {
        tft.startWrite();


        for (uint8_t bit = 0;
             bit < bitCount;
             bit++)
        {
            const uint8_t mask =
                (uint8_t)(
                    0x80u >> bit
                );


            if ((changed & mask) == 0)
            {
                continue;
            }


            const uint16_t color =
                (newValue & mask)
                    ? TFT_WHITE
                    : TFT_BLACK;


            for (uint8_t rep = 0;
                 rep < repeat;
                 rep++)
            {
                const uint16_t graphicalRow =
                    (uint16_t)bit *
                    repeat +
                    rep;


                const uint16_t yy =
                    screenY +
                    graphicalRow *
                    pitch;


                tft.fillRect(
                    logicalX * 4,
                    yy,

                    COLUMN_WIDTH,
                    blockHeight,

                    color
                );


                renderRects++;
            }
        }


        tft.endWrite();


        renderColumnsDelta++;
    }


    columnState[
        region
    ][logicalX] =
        newValue;


    invalidateOverlappingRegion(
        region,
        logicalX
    );
}


// =============================================================================
// Parser
// =============================================================================

void parseNext(
    uint16_t c)
{
    // =========================================================================
    // STATE_INIT
    // =========================================================================

    if (state ==
        STATE_INIT)
    {
        if ((c & 0x1000) == 0)
        {
            startNewCommand(
                c
            );
        }


        return;
    }


    // =========================================================================
    // STATE_CMD
    // =========================================================================

    if (state ==
        STATE_CMD)
    {
        /*
         * More command/header words.
         */
        if ((c & 0x1000) == 0)
        {
            if (cmd_idx >=
                ARRAY_COUNT(cmd) - 1)
            {
                parserErrors++;

                resetParser();

                return;
            }


            cmd[++cmd_idx] =
                c;


            return;
        }


        /*
         * First DATA word.
         */
        if (((uint16_t)cmd_idx + 1U) >=
            ARRAY_COUNT(cmd))
        {
            parserErrors++;

            resetParser();

            return;
        }


        state =
            STATE_DATA;


        cmd[
            cmd_idx + 1
        ] = c;


        data_idx =
            0;


        /*
         * Proven original decoder.
         */
        processIndicators();


        probeBeginPacket();


        if (!isRenderedCommand(
                cmd[0]))
        {
            ignoredPackets++;
        }


        return;
    }


    // =========================================================================
    // STATE_DATA
    // =========================================================================

    if (state ==
        STATE_DATA)
    {
        // ---------------------------------------------------------------------
        // Universal packet termination
        // ---------------------------------------------------------------------

        if (c ==
            0x0BEE)
        {
            probeEndPacket();


            packetsEnded++;


            resetParser();

            return;
        }


        // ---------------------------------------------------------------------
        // Unknown packet
        // ---------------------------------------------------------------------

        if (!isRenderedCommand(
                cmd[0]))
        {
            return;
        }


        probeContinuePacket(
            c
        );


        // =====================================================================
        // Short graph form
        // =====================================================================

        if (cmd_idx ==
            2)
        {
            if (cmd[0] ==
                0x0BB3)
            {
                if (posx == 0)
                {
                    posx =
                        ((cmd[1] &
                          0x000F) *
                         HSTEP) +

                        (cmd[2] &
                         0x000F);
                }


                drawPackedColumnDelta(
                    REGION_BB3_192,

                    posx,
                    192,

                    cmd[3],

                    8,
                    2,

                    3,
                    4
                );
            }


            if (cmd[0] ==
                0x0BB0)
            {
                if (posx == 0)
                {
                    posx =
                        ((cmd[0] &
                          0x000F) *
                         HSTEP) +

                        (cmd[1] &
                         0x000F);
                }


                drawPackedColumnDelta(
                    REGION_BB0_136,

                    posx,
                    136,

                    cmd[3],

                    8,
                    2,

                    3,
                    4
                );
            }


            resetParser();

            return;
        }


        // =====================================================================
        // BB4 matrix
        // =====================================================================

        if ((cmd[0] ==
             0x0BB4) &&

            (cmd[3] ==
             0x0BE0) &&

            (cmd_idx ==
             3))
        {
            if (posx == 0)
            {
                posx =
                    ((cmd[1] &
                      0x000F) *
                     HSTEP +

                     (cmd[2] &
                      0x000F))
                    + 1;
            }


            posx++;

            data_idx++;

            return;
        }


        /*
         * Remaining matrix DATA must carry the software marker.
         */
        if (c <
            0x1000)
        {
            return;
        }


        // =====================================================================
        // BB3 matrix
        // =====================================================================

        if ((cmd[0] ==
             0x0BB3) &&

            (cmd[3] ==
             0x0BE0) &&

            (cmd_idx ==
             3))
        {
            if (posx == 0)
            {
                posx =
                    ((cmd[1] &
                      0x000F) *
                     HSTEP +

                     (cmd[2] &
                      0x000F))
                    + 1;
            }


            if (data_idx == 0)
            {
                drawPackedColumnDelta(
                    REGION_BB3_200,

                    posx,
                    200,

                    cmd[4],

                    8,
                    2,

                    3,
                    4
                );


                posx++;
            }


            drawPackedColumnDelta(
                REGION_BB3_200,

                posx,
                200,

                c,

                8,
                2,

                3,
                4
            );


            posx++;

            data_idx++;

            return;
        }


        // =====================================================================
        // BB2 matrix
        // =====================================================================

        if ((cmd[0] ==
             0x0BB2) &&

            (cmd[3] ==
             0x0BE0) &&

            (cmd_idx ==
             3))
        {
            if (posx == 0)
            {
                posx =
                    ((cmd[1] &
                      0x000F) *
                     HSTEP +

                     (cmd[2] &
                      0x000F))
                    + 1;
            }


            if (data_idx == 0)
            {
                drawPackedColumnDelta(
                    REGION_BB2_263,

                    posx,
                    263,

                    cmd[4],

                    8,
                    1,

                    3,
                    4
                );


                posx++;
            }


            drawPackedColumnDelta(
                REGION_BB2_263,

                posx,
                263,

                c,

                8,
                1,

                3,
                4
            );


            posx++;

            data_idx++;

            return;
        }


        // =====================================================================
        // BB1 matrix
        // =====================================================================

        if ((cmd[0] ==
             0x0BB1) &&

            (cmd[3] ==
             0x0BE0) &&

            (cmd_idx ==
             3))
        {
            if (posx == 0)
            {
                posx =
                    ((cmd[1] &
                      0x000F) *
                     HSTEP +

                     (cmd[2] &
                      0x000F))
                    + 1;
            }


            if (data_idx == 0)
            {
                /*
                 * Reference renderer uses raw page-1 bitmap columns X=0..88.
                 * Our posx is raw X + 1, therefore the local limit is 89.
                 * Columns beyond that belong to dedicated BANK/CH/labels.
                 */
                if (posx <= 89)
                {
                    drawPackedColumnDelta(
                        REGION_BB1_60,

                        posx,
                        60,

                        cmd[4],

                        8,
                        1,

                        8,
                        9
                    );
                }


                posx++;
            }


            if (posx <= 89)
            {
                drawPackedColumnDelta(
                    REGION_BB1_60,

                    posx,
                    60,

                    c,

                    8,
                    1,

                    8,
                    9
                );
            }


            posx++;

            data_idx++;

            return;
        }


        // =====================================================================
        // BB0 matrix
        // =====================================================================

        if ((cmd[0] ==
             0x0BB0) &&

            (cmd[3] ==
             0x0BE0) &&

            (cmd_idx ==
             3))
        {
            if (posx == 0)
            {
                posx =
                    ((cmd[1] &
                      0x000F) *
                     HSTEP +

                     (cmd[2] &
                      0x000F))
                    + 1;
            }


            if (data_idx == 0)
            {
                drawPackedColumnDelta(
                    REGION_BB0_136,

                    posx,
                    136,

                    cmd[4],

                    8,
                    2,

                    3,
                    4
                );


                posx++;
            }


            drawPackedColumnDelta(
                REGION_BB0_136,

                posx,
                136,

                c,

                8,
                2,

                3,
                4
            );


            posx++;

            data_idx++;

            return;
        }
    }
}


// =============================================================================
// Latched BANK overlay
//
// The reference implementation renders page-1 bitmap columns only through
// X=88.  BANK lives to the right of that normal bitmap area and is therefore
// drawn explicitly.
// =============================================================================

void renderLatchedBank()
{
    if (!probeBankRenderDirty ||
        probeStableBank == 0xFFFF)
    {
        return;
    }


    probeBankRenderDirty =
        false;


    const uint8_t leftMask =
        (uint8_t)(
            probeStableBank >> 8
        );

    const uint8_t rightMask =
        (uint8_t)(
            probeStableBank & 0x00FF
        );


    /*
     * RightSegments[0..6]  = BANK right digit a..g
     * RightSegments[7..13] = BANK left  digit a..g
     */
    for (uint8_t seg = 0;
         seg < 7;
         seg++)
    {
        const uint16_t colorRight =
            (rightMask & (1U << seg))
                ? TFT_WHITE
                : TFT_BLACK;

        const uint16_t colorLeft =
            (leftMask & (1U << seg))
                ? TFT_WHITE
                : TFT_BLACK;


        const sRightSegment &r =
            RightSegments[seg];

        const sRightSegment &l =
            RightSegments[7 + seg];


        mFillRect(
            r.x,
            r.y,
            r.w,
            r.h,
            colorRight
        );


        mFillRect(
            l.x,
            l.y,
            l.w,
            l.h,
            colorLeft
        );
    }


    /*
     * BANK label from the reference right-side layout.
     */
    tft.setTextFont(1);
    tft.setTextSize(2);
    tft.setTextColor(
        TFT_WHITE,
        TFT_BLACK
    );
    tft.setCursor(
        BANK_LABEL_X,
        BANK_LABEL_Y
    );
    tft.print(
        "BANK"
    );


    probeBankRendered =
        probeStableBank;

    probeBankRenders++;
}



// =============================================================================
// Latched CH overlay
// =============================================================================

inline void drawRightSegmentEntry(
    uint16_t index,
    bool on)
{
    const sRightSegment &s =
        RightSegments[index];


    mFillRect(
        s.x,
        s.y,
        s.w,
        s.h,

        on
            ? TFT_WHITE
            : TFT_BLACK
    );
}


void renderOneChCharacter(
    uint16_t mask,
    uint16_t baseIndex)
{
    /*
     * a..f
     */
    for (uint8_t bit = 0;
         bit < 6;
         bit++)
    {
        drawRightSegmentEntry(
            baseIndex + bit,
            (mask & (1U << bit)) != 0
        );
    }


    /*
     * g1, g2
     */
    drawRightSegmentEntry(
        baseIndex + 6,
        (mask & (1U << 6)) != 0
    );

    drawRightSegmentEntry(
        baseIndex + 7,
        (mask & (1U << 7)) != 0
    );


    /*
     * j consists of four small rectangles.
     */
    const bool jOn =
        (mask & (1U << 8)) != 0;


    for (uint8_t i = 0;
         i < 4;
         i++)
    {
        drawRightSegmentEntry(
            baseIndex + 8 + i,
            jOn
        );
    }


    /*
     * m consists of four small rectangles.
     */
    const bool mOn =
        (mask & (1U << 9)) != 0;


    for (uint8_t i = 0;
         i < 4;
         i++)
    {
        drawRightSegmentEntry(
            baseIndex + 12 + i,
            mOn
        );
    }
}


// =============================================================================
// Exact original compact "CH" glyph, 11 x 16 pixels.
//
// Reference Font1611_Table entry @1024:
//   "CH" (11 pixels wide)
// =============================================================================

static const uint16_t CompactChGlyph[16] =
{
    0x0000,
    0x0000,
    0x0000,
    0x3220,
    0x4A20,
    0x8220,
    0x8220,
    0x83E0,
    0x8220,
    0x8220,
    0x4A20,
    0x3220,
    0x0000,
    0x0000,
    0x0000,
    0x0000
};


void drawCompactChGlyph(
    int16_t x,
    int16_t y,
    uint16_t fg,
    uint16_t bg)
{
    /*
     * Clear the complete glyph rectangle first so a previous state cannot
     * leave stale pixels.
     */
    tft.fillRect(
        x,
        y,
        11,
        16,
        bg
    );


    for (uint8_t row = 0;
         row < 16;
         row++)
    {
        const uint16_t bits =
            CompactChGlyph[row];


        for (uint8_t col = 0;
             col < 11;
             col++)
        {
            /*
             * The source table stores the 11 visible pixels in bits 15..5.
             */
            if (bits &
                (uint16_t)(0x8000U >> col))
            {
                tft.drawPixel(
                    x + col,
                    y + row,
                    fg
                );
            }
        }
    }
}


void renderLatchedCh()
{
    if (!probeChRenderDirty ||
        probeStableChLeft == 0xFFFF ||
        probeStableChRight == 0xFFFF)
    {
        return;
    }


    probeChRenderDirty =
        false;


    /*
     * RightSegments:
     *   0..13  BANK
     *   14..29 CH right character C1
     *   30..45 CH left  character C2
     */
    renderOneChCharacter(
        probeStableChRight,
        14
    );


    renderOneChCharacter(
        probeStableChLeft,
        30
    );


    /*
     * Original compact 11x16 CH marker.
     * It is shifted a few pixels to the right together with the CH digits.
     */
    drawCompactChGlyph(
        CH_LABEL_X,
        CH_LABEL_Y,
        TFT_WHITE,
        TFT_BLACK
    );


    probeChRenders++;
}


inline uint8_t probeWindowByte(
    uint8_t address)
{
    if (address < PROBE_ADDR_FIRST ||
        address > PROBE_ADDR_LAST)
    {
        return 0;
    }

    return probeWindowOr[
        address - PROBE_ADDR_FIRST
    ];
}


inline uint8_t probeWindowBankMask(
    bool left)
{
    uint8_t out = 0;

    if (left)
    {
        const uint8_t a61 = probeWindowByte(0x61);
        const uint8_t a6D = probeWindowByte(0x6D);

        if (a61 & 0x80) out |= (1 << 0); // a
        if (a6D & 0x40) out |= (1 << 1); // b
        if (a6D & 0x10) out |= (1 << 2); // c
        if (a61 & 0x10) out |= (1 << 3); // d
        if (a61 & 0x20) out |= (1 << 4); // e
        if (a61 & 0x40) out |= (1 << 5); // f
        if (a6D & 0x20) out |= (1 << 6); // g
    }
    else
    {
        const uint8_t a6E = probeWindowByte(0x6E);
        const uint8_t a74 = probeWindowByte(0x74);

        if (a6E & 0x80) out |= (1 << 0); // a
        if (a74 & 0x40) out |= (1 << 1); // b
        if (a74 & 0x10) out |= (1 << 2); // c
        if (a6E & 0x10) out |= (1 << 3); // d
        if (a6E & 0x20) out |= (1 << 4); // e
        if (a6E & 0x40) out |= (1 << 5); // f
        if (a74 & 0x20) out |= (1 << 6); // g
    }

    return out;
}


inline uint16_t probeWindowChMask(
    bool left)
{
    uint16_t out = 0;

    if (left)
    {
        if (probeWindowByte(0x61) & 0x08) out |= (1 << 0); // a
        if (probeWindowByte(0x6D) & 0x08) out |= (1 << 1); // b
        if (probeWindowByte(0x6C) & 0x08) out |= (1 << 2); // c
        if (probeWindowByte(0x6A) & 0x08) out |= (1 << 3); // d
        if (probeWindowByte(0x69) & 0x08) out |= (1 << 4); // e
        if (probeWindowByte(0x68) & 0x08) out |= (1 << 5); // f

        if (probeWindowByte(0x68) & 0x02) out |= (1 << 6); // g1
        if (probeWindowByte(0x6C) & 0x02) out |= (1 << 7); // g2
        if (probeWindowByte(0x6D) & 0x02) out |= (1 << 8); // j
        if (probeWindowByte(0x69) & 0x02) out |= (1 << 9); // m
    }
    else
    {
        if (probeWindowByte(0x74) & 0x08) out |= (1 << 0); // a
        if (probeWindowByte(0x73) & 0x08) out |= (1 << 1); // b
        if (probeWindowByte(0x72) & 0x08) out |= (1 << 2); // c
        if (probeWindowByte(0x70) & 0x08) out |= (1 << 3); // d
        if (probeWindowByte(0x6F) & 0x08) out |= (1 << 4); // e
        if (probeWindowByte(0x6E) & 0x08) out |= (1 << 5); // f

        if (probeWindowByte(0x6E) & 0x02) out |= (1 << 6); // g1
        if (probeWindowByte(0x72) & 0x02) out |= (1 << 7); // g2
        if (probeWindowByte(0x73) & 0x02) out |= (1 << 8); // j
        if (probeWindowByte(0x6F) & 0x02) out |= (1 << 9); // m
    }

    return out;
}


#ifdef SERIAL_DEBUG

void printHex2Probe(
    uint8_t value)
{
    if (value < 0x10)
        Serial.print('0');

    Serial.print(value, HEX);
}


void printHex3Probe(
    uint16_t value)
{
    value &= 0x03FF;

    if (value < 0x100)
        Serial.print('0');

    if (value < 0x10)
        Serial.print('0');

    Serial.print(value, HEX);
}


void processProbeWindow(
    uint32_t now)
{
    if (probeWindowStartMs == 0)
    {
        probeWindowStartMs = now;
        return;
    }

    if ((uint32_t)(now - probeWindowStartMs) < PROBE_WINDOW_MS)
        return;

    probeWindowStartMs = now;
    probeWindowNumber++;

    if (!probeWindowHadData)
        return;


    const uint8_t bankL =
        probeWindowBankMask(true);

    const uint8_t bankR =
        probeWindowBankMask(false);

    const uint16_t chL =
        probeWindowChMask(true);

    const uint16_t chR =
        probeWindowChMask(false);

    const uint8_t indicators =
        probeWindowByte(0x5F);

    const uint8_t chGlyph =
        probeWindowByte(0x75);


    const char bankLc =
        decode7Segment(bankL);

    const char bankRc =
        decode7Segment(bankR);


    const uint16_t bankCandidate =
        ((uint16_t)bankL << 8) |
        bankR;


    /*
     * A complete BANK update exists only in one short burst.  Zero-only
     * windows follow, therefore requiring repeated identical windows can
     * never work.
     *
     * Accept only a complete two-digit mask.  Partial windows such as
     * [00 3F] are ignored.
     */
    if (bankLc >= '0' &&
        bankLc <= '9' &&
        bankRc >= '0' &&
        bankRc <= '9' &&
        bankL != 0x00 &&
        bankR != 0x00)
    {
        probeLastBankCandidate =
            bankCandidate;

        probeBankCandidateRepeats =
            1;


        if (probeStableBank !=
            bankCandidate)
        {
            probeStableBank =
                bankCandidate;

            probeBankRenderDirty =
                true;

            probeBankLatches++;
        }
    }
    else
    {
        probeBankCandidateRepeats =
            0;
    }


    /*
     * A complete CH burst is identified by the dedicated CH glyph
     * (address 0x75, mask 0x40) being present in the same aggregate window.
     *
     * Unlike BANK, CH is not forced through a 7-segment decoder.  The two
     * raw 10-bit masks are latched exactly as observed.
     */
    if ((chGlyph & 0x40) != 0 &&
        chL != 0 &&
        chR != 0)
    {
        if (probeStableChLeft != chL ||
            probeStableChRight != chR)
        {
            probeStableChLeft =
                chL;

            probeStableChRight =
                chR;

            probeChRenderDirty =
                true;

            probeChLatches++;
        }
    }


    Serial.print("AGG#");
    Serial.print(probeWindowNumber);

    Serial.print(" BANK=");
    Serial.print(bankLc);
    Serial.print(bankRc);

    Serial.print(" [");
    printHex2Probe(bankL);
    Serial.print(' ');
    printHex2Probe(bankR);
    Serial.print(']');

    Serial.print(" valid=");
    Serial.print(probeBankCandidateRepeats);

    if (probeStableBank != 0xFFFF)
    {
        const uint8_t stableL =
            (uint8_t)(probeStableBank >> 8);

        const uint8_t stableR =
            (uint8_t)(probeStableBank & 0xFF);

        Serial.print(" STABLE=");
        Serial.print(decode7Segment(stableL));
        Serial.print(decode7Segment(stableR));
    }

    Serial.print(" CH[");
    printHex3Probe(chL);
    Serial.print(' ');
    printHex3Probe(chR);
    Serial.print(']');


    if (probeStableChLeft != 0xFFFF &&
        probeStableChRight != 0xFFFF)
    {
        Serial.print(" CHSTABLE[");
        printHex3Probe(probeStableChLeft);
        Serial.print(' ');
        printHex3Probe(probeStableChRight);
        Serial.print(']');
    }


    Serial.print(" 5F=");
    printHex2Probe(indicators);

    Serial.print(" 75=");
    printHex2Probe(chGlyph);

    Serial.println();


    for (uint16_t i = 0;
         i < ARRAY_COUNT(probeWindowOr);
         i++)
    {
        probeWindowOr[i] = 0;
    }

    probeWindowHadData = false;
}

#endif


#ifdef SERIAL_DEBUG

void printProbeEvents()
{
    uint16_t printed = 0;

    while (probeEventTail != probeEventHead)
    {
        const ProbeEvent &e =
            probeEvents[probeEventTail & PROBE_EVENT_RING_MASK];

        probeEventTail++;

        Serial.print("BB1 addr=");

        if (e.address < 0x10)
            Serial.print('0');

        Serial.print(e.address, HEX);

        Serial.print(" hdr3=");

        if (e.header3 < 0x10)
            Serial.print('0');

        Serial.print(e.header3, HEX);

        Serial.print(" ");

        if (e.oldValue == 0xFF)
        {
            Serial.print("--");
        }
        else
        {
            if (e.oldValue < 0x10)
                Serial.print('0');

            Serial.print(e.oldValue, HEX);
        }

        Serial.print(" -> ");

        if (e.value < 0x10)
            Serial.print('0');

        Serial.println(e.value, HEX);

        printed++;

        if (printed >= 24)
            break;
    }
}

#endif


// =============================================================================
// Diagnostics
// =============================================================================

#ifdef SERIAL_DEBUG

void printDiagnostics()
{
    const uint32_t head =
        ring_head;

    const uint32_t tail =
        ring_tail;


    Serial.print(
        "ring used="
    );

    Serial.print(
        head - tail
    );


    Serial.print(
        " high="
    );

    Serial.print(
        ring_high_water
    );


    Serial.print(
        " overflow="
    );

    Serial.print(
        ring_overflow
    );


    // -------------------------------------------------------------------------
    // Parser
    // -------------------------------------------------------------------------

    Serial.print(
        " | packets="
    );

    Serial.print(
        packetsEnded
    );


    Serial.print(
        " parserErr="
    );

    Serial.print(
        parserErrors
    );


    Serial.print(
        " ignored="
    );

    Serial.print(
        ignoredPackets
    );


    // -------------------------------------------------------------------------
    // BANK / CH RAM
    // -------------------------------------------------------------------------

    Serial.print(
        " | rightPkt="
    );

    Serial.print(
        rightRamPackets
    );


    Serial.print(
        " bytes="
    );

    Serial.print(
        rightRamBytes
    );


    Serial.print(
        " commits="
    );

    Serial.print(
        rightRamCommits
    );


    // -------------------------------------------------------------------------
    // Graphics
    // -------------------------------------------------------------------------

    Serial.print(
        " | probeWrites="
    );

    Serial.print(
        probeWritesSeen
    );

    Serial.print(
        " probeChanges="
    );

    Serial.print(
        probeChangesSeen
    );

    Serial.print(
        " probeOv="
    );

    Serial.print(
        probeEventOverflow
    );


    Serial.print(
        " bankLatch="
    );

    Serial.print(
        probeBankLatches
    );


    Serial.print(
        " bankRender="
    );

    Serial.print(
        probeBankRenders
    );


    Serial.print(
        " chLatch="
    );

    Serial.print(
        probeChLatches
    );


    Serial.print(
        " chRender="
    );

    Serial.print(
        probeChRenders
    );


    Serial.print(
        " | col="
    );

    Serial.print(
        renderColumnRequests
    );


    Serial.print(
        " skipped="
    );

    Serial.print(
        renderColumnsSkipped
    );


    if (renderColumnRequests != 0)
    {
        const uint32_t percent =
            (uint32_t)(
                ((uint64_t)
                    renderColumnsSkipped *
                 100ULL)
                /
                renderColumnRequests
            );


        Serial.print(
            " ("
        );

        Serial.print(
            percent
        );

        Serial.print(
            "%)"
        );
    }


    Serial.print(
        " full="
    );

    Serial.print(
        renderColumnsFull
    );


    Serial.print(
        " delta="
    );

    Serial.print(
        renderColumnsDelta
    );


    Serial.print(
        " bits="
    );

    Serial.print(
        renderChangedBits
    );


    Serial.print(
        " rects="
    );

    Serial.print(
        renderRects
    );


    // -------------------------------------------------------------------------
    // Existing indicators
    // -------------------------------------------------------------------------

    Serial.print(
        " | labels="
    );

    Serial.print(
        renderLabels
    );

    Serial.print(
        "/"
    );

    Serial.print(
        renderLabelsSkipped
    );


    Serial.print(
        " digits="
    );

    Serial.print(
        renderDigits
    );

    Serial.print(
        "/"
    );

    Serial.print(
        renderDigitsSkipped
    );


    // -------------------------------------------------------------------------
    // New isolated right-side decoder
    // -------------------------------------------------------------------------

    Serial.print(
        " rightLbl="
    );

    Serial.print(
        renderRightLabels
    );

    Serial.print(
        "/"
    );

    Serial.print(
        renderRightLabelsSkipped
    );


    Serial.print(
        " rightSeg="
    );

    Serial.print(
        renderRightSegments
    );

    Serial.print(
        "/"
    );

    Serial.println(
        renderRightSegmentsSkipped
    );
}

#endif


// =============================================================================
// Setup
// =============================================================================

void setup(void)
{
    // -------------------------------------------------------------------------
    // TFT FIRST
    // -------------------------------------------------------------------------

    tft.init();

    tft.setRotation(3);


#if TFT_STARTUP_TEST

    tft.fillScreen(TFT_RED);
    delay(150);

    tft.fillScreen(TFT_GREEN);
    delay(150);

    tft.fillScreen(TFT_BLUE);
    delay(150);

#endif


    tft.fillScreen(
        TFT_BLACK
    );


    tft.setTextColor(
        TFT_WHITE,
        TFT_BLACK
    );

    tft.setTextFont(1);
    tft.setTextSize(2);


    // -------------------------------------------------------------------------
    // Internal state
    // -------------------------------------------------------------------------

    invalidateDisplayCache();


    for (uint16_t i = 0;
         i < ARRAY_COUNT(probeValid);
         i++)
    {
        probeValid[i] = false;
        probeValue[i] = 0;
        probeWindowOr[i] = 0;
    }

    probeWindowHadData = false;
    probeWindowStartMs = 0;
    probeWindowNumber = 0;

    probeLastBankCandidate = 0xFFFF;
    probeBankCandidateRepeats = 0;
    probeStableBank = 0xFFFF;

    probeBankRenderDirty = false;
    probeBankRendered = 0xFFFF;

    probeBankLatches = 0;
    probeBankRenders = 0;

    probeStableChLeft = 0xFFFF;
    probeStableChRight = 0xFFFF;

    probeChRenderDirty = false;

    probeChLatches = 0;
    probeChRenders = 0;

    probeEventHead = 0;
    probeEventTail = 0;
    probeEventOverflow = 0;

    probeWritesSeen = 0;
    probeChangesSeen = 0;


    ring_head = 0;
    ring_tail = 0;

    ring_overflow = 0;
    ring_high_water = 0;


#ifdef SERIAL_DEBUG

    Serial.begin(230400);

    Serial.println();

    Serial.println(
        "VR5000 STABLE + BANK/CH renderer v3"
    );

    Serial.print(
        "CPU SPEED: "
    );

    Serial.println(
        F_CPU
    );

#endif


    // -------------------------------------------------------------------------
    // Scanner GPIO
    // -------------------------------------------------------------------------

    pinMode(PA0, INPUT_PULLDOWN);   // /WR
    pinMode(PA2, INPUT_PULLDOWN);   // /A0

    pinMode(PD0, INPUT_PULLDOWN);
    pinMode(PD1, INPUT_PULLDOWN);
    pinMode(PD2, INPUT_PULLDOWN);
    pinMode(PD3, INPUT_PULLDOWN);
    pinMode(PD4, INPUT_PULLDOWN);
    pinMode(PD5, INPUT_PULLDOWN);
    pinMode(PD6, INPUT_PULLDOWN);
    pinMode(PD7, INPUT_PULLDOWN);

    pinMode(PD8,  INPUT_PULLDOWN);
    pinMode(PD9,  INPUT_PULLDOWN);
    pinMode(PD10, INPUT_PULLDOWN);
    pinMode(PD11, INPUT_PULLDOWN);
    pinMode(PD12, INPUT_PULLDOWN);
    pinMode(PD13, INPUT_PULLDOWN);
    pinMode(PD14, INPUT_PULLDOWN);
    pinMode(PD15, INPUT_PULLDOWN);


    /*
     * Clear stale EXTI state before enabling interrupts.
     */
    __HAL_GPIO_EXTI_CLEAR_IT(
        GPIO_PIN_0
    );

    __HAL_GPIO_EXTI_CLEAR_IT(
        GPIO_PIN_2
    );


    // -------------------------------------------------------------------------
    // Interrupts LAST
    // -------------------------------------------------------------------------

    attachInterrupt(
        digitalPinToInterrupt(PA0),
        NULL,
        RISING
    );


    attachInterrupt(
        digitalPinToInterrupt(PA2),
        NULL,
        FALLING
    );
}


// =============================================================================
// Main loop
// =============================================================================

void loop()
{
    uint16_t c;


#ifdef SERIAL_DEBUG

    uint32_t lastDiag =
        0;

#endif


    while (true)
    {
        /*
         * Always drain scanner traffic first.
         */
        if (removeFromRing(c))
        {
            parseNext(
                c
            );

            continue;
        }


#ifdef SERIAL_DEBUG

        /*
         * Only emit debug data when the ring is empty.
         *
         * This keeps Serial I/O away from time-critical input bursts.
         */
        const uint32_t now =
            millis();


        processProbeWindow(
            now
        );


        renderLatchedBank();


        renderLatchedCh();


        if ((uint32_t)
            (now - lastDiag) >=
            1000)
        {
            lastDiag =
                now;


            printDiagnostics();
        }

#endif
    }
}

