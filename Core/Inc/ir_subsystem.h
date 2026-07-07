/**
 * @file ir_subsystem.h
 * @brief Learn IR with TSMP96000 and transmit IR with TSAL6200.
 */
#ifndef IR_SUBSYSTEM_H
#define IR_SUBSYSTEM_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

#define IR_CARRIER_MIN_HZ 30000u
#define IR_CARRIER_MAX_HZ 60000u
#define IR_CARRIER_DEFAULT_HZ 38000u
#define IR_MAX_EDGES 256u

/** @brief Result of an IR operation. */
typedef enum {
  IR_OK,
  IR_BUSY,
  IR_TIMEOUT,
  IR_BUFFER_FULL,
  IR_UNSUPPORTED,
  IR_BAD_ARGUMENT,
  IR_HAL_ERROR,
} Ir_Status;

/** @brief Known protocol type, or raw if unknown. */
typedef enum {
  IR_PROTOCOL_RAW,
  IR_PROTOCOL_NEC,
  IR_PROTOCOL_SONY_SIRC,
  IR_PROTOCOL_RC5,
  IR_PROTOCOL_STATEFUL_AC,
} Ir_Protocol;

/** @brief A mark has carrier; a space is silence. */
typedef enum {
  IR_MARK,
  IR_SPACE,
} Ir_EdgeType;

/** @brief One mark or space duration. */
typedef struct {
  Ir_EdgeType type;
  uint32_t duration_us;
} Ir_Edge;

/** @brief Learned signal stored as mark/space timings, not raw carrier edges. */
typedef struct {
  uint32_t carrier_hz;
  uint16_t edge_count;
  Ir_Protocol protocol;
  Ir_Edge edges[IR_MAX_EDGES];
} Ir_Waveform;

/** @brief Basic facts found while analyzing a learned signal. */
typedef struct {
  uint32_t carrier_hz;
  uint16_t frame_count;
  bool likely_stateful;
} Ir_Analysis;

/** @brief AC mode for stateful remotes. */
typedef enum {
  IR_AC_AUTO,
  IR_AC_COOL,
  IR_AC_HEAT,
  IR_AC_DRY,
  IR_AC_FAN,
} Ir_AcMode;

/** @brief AC fan speed for stateful remotes. */
typedef enum {
  IR_FAN_AUTO,
  IR_FAN_LOW,
  IR_FAN_MEDIUM,
  IR_FAN_HIGH,
} Ir_AcFan;

/** @brief Full AC state used to generate one complete IR frame. */
typedef struct {
  bool power_on;
  Ir_AcMode mode;
  Ir_AcFan fan;
  bool swing_on;
  int8_t temperature_c;
} Ir_AcState;

/** @brief Initialize IR state. */
void Ir_Init(void);

/** @brief Start learning from the active-low TSMP96000 output. */
Ir_Status Ir_CaptureStart(Ir_Waveform* waveform);

/** @brief Poll capture work from the main loop. */
Ir_Status Ir_CapturePoll(void);

/** @brief Stop learning and finalize the waveform. */
Ir_Status Ir_CaptureStop(void);

/** @brief true while a learn operation is active. */
bool Ir_CaptureIsActive(void);

/** @brief Analyze a learned waveform. */
Ir_Status Ir_Analyze(const Ir_Waveform* waveform, Ir_Analysis* analysis);

/** @brief Transmit a waveform through the transistor-driven TSAL6200. */
Ir_Status Ir_Transmit(const Ir_Waveform* waveform, uint8_t repeat_count);

/** @brief true while transmit is active. */
bool Ir_TransmitIsBusy(void);

/** @brief Stop any active transmit. */
void Ir_TransmitCancel(void);

/** @brief Generate a complete AC-style frame from state. */
Ir_Status Ir_GenerateAcFrame(const Ir_AcState* state, Ir_Waveform* waveform);

/** @brief Timer-capture ISR hook for receiver edges. */
void Ir_CaptureEdgeFromISR(uint32_t captured_ticks, bool pin_is_low);

/** @brief Timer ISR hook for transmit mark/space timing. */
void Ir_TransmitTimerFromISR(void);

#ifdef __cplusplus
}
#endif

#endif /* IR_SUBSYSTEM_H */
