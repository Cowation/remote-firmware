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
#define IR_MAX_EDGES 512u
#define IR_EDGE_DURATION_MAX_US 0x7FFFFFFFu
#define IR_CAPTURE_IDLE_TIMEOUT_MS 120u
#define IR_CAPTURE_START_TIMEOUT_MS 5000u

/** @brief Result of an IR operation. */
typedef enum {
  IR_OK,
  IR_BUSY,
  IR_CANCELLED,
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
  /*
   * Captured edges always alternate between mark and space, so one bit is
   * sufficient for the level. Keeping an edge to one word lets long AC frames
   * fit in the STM32F103's 20 KiB SRAM.
   */
  uint32_t type : 1;
  uint32_t duration_us : 31;
} Ir_Edge;

_Static_assert(sizeof(Ir_Edge) == sizeof(uint32_t),
               "Ir_Edge must remain one 32-bit word");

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
  Ir_Protocol protocol;
  bool decoded;
  bool repeat;
  uint16_t bit_count;
  uint32_t address;
  uint32_t command;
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

/**
 * @brief Initialize the IR subsystem and leave all IR timers inactive.
 */
void Ir_Init(void);

/**
 * @brief Start learning a waveform from the active-low TSMP96000 output.
 *
 * @param[out] waveform Destination populated while capture is active. It must
 *                      remain valid until capture completes or is stopped.
 * @retval IR_OK Capture started successfully.
 * @retval IR_BUSY A capture or transmission is already active.
 * @retval IR_BAD_ARGUMENT @p waveform is NULL.
 * @retval IR_HAL_ERROR The platform capture timer could not be started.
 */
Ir_Status Ir_CaptureStart(Ir_Waveform* waveform);

/**
 * @brief Poll capture completion and timeout handling from the main loop.
 *
 * @retval IR_BUSY Capture is still in progress.
 * @retval IR_OK Capture completed and the waveform was finalized.
 * @retval IR_TIMEOUT No signal arrived before the start timeout.
 * @retval IR_BUFFER_FULL The destination waveform ran out of edge storage.
 * @retval IR_UNSUPPORTED The measured carrier is outside the supported range.
 * @retval IR_HAL_ERROR A capture platform operation failed.
 */
Ir_Status Ir_CapturePoll(void);

/**
 * @brief Stop an active learning operation and finalize its waveform.
 *
 * @retval IR_OK The waveform and carrier frequency were finalized.
 * @retval IR_BAD_ARGUMENT No capture is active.
 * @retval IR_TIMEOUT The capture did not contain a usable signal.
 * @retval IR_BUFFER_FULL The final mark did not fit in the waveform.
 * @retval IR_UNSUPPORTED The carrier frequency could not be measured or is
 *                        outside the supported range.
 */
Ir_Status Ir_CaptureStop(void);

/**
 * @brief Cancel capture without accepting or analyzing the partial waveform.
 */
void Ir_CaptureCancel(void);

/**
 * @brief Check whether a learning operation is active.
 *
 * @return true while capture is active; otherwise false.
 */
bool Ir_CaptureIsActive(void);

/**
 * @brief Analyze a learned waveform and decode a supported protocol if found.
 *
 * Unrecognized but valid waveforms are reported as IR_PROTOCOL_RAW.
 *
 * @param[in] waveform Waveform to validate and analyze.
 * @param[out] analysis Protocol, carrier, frame, and decoded-field result.
 * @retval IR_OK Analysis completed, including a valid raw fallback.
 * @retval IR_BAD_ARGUMENT An argument or waveform field is invalid.
 */
Ir_Status Ir_Analyze(const Ir_Waveform* waveform, Ir_Analysis* analysis);

/**
 * @brief Transmit a waveform through the transistor-driven TSAL6200.
 *
 * @param[in] waveform Waveform to transmit. It must remain valid until
 *                     Ir_TransmitIsBusy() returns false.
 * @param[in] repeat_count Number of additional transmissions after the first.
 * @retval IR_OK Asynchronous transmission started.
 * @retval IR_BUSY A capture or transmission is already active.
 * @retval IR_BAD_ARGUMENT The waveform is invalid.
 * @retval IR_HAL_ERROR A platform timer or carrier operation failed.
 */
Ir_Status Ir_Transmit(const Ir_Waveform* waveform, uint8_t repeat_count);

/**
 * @brief Check whether an asynchronous transmission is active.
 *
 * @return true while transmission is active; otherwise false.
 */
bool Ir_TransmitIsBusy(void);

/**
 * @brief Poll the terminal state of the asynchronous transmitter.
 *
 * @retval IR_BUSY Transmission is still active.
 * @retval IR_OK Transmission completed successfully.
 * @retval IR_CANCELLED Transmission was cancelled.
 * @retval IR_HAL_ERROR Envelope scheduling failed.
 */
Ir_Status Ir_TransmitPoll(void);

/**
 * @brief Cancel an active transmission and force the carrier output off.
 */
void Ir_TransmitCancel(void);

/**
 * @brief Generate a complete AC-style frame from appliance state.
 *
 * A real appliance-specific encoder is required. Until one is selected this
 * function validates the state and returns IR_UNSUPPORTED.
 *
 * @param[in] state Complete desired air-conditioner state.
 * @param[out] waveform Destination initialized for a stateful AC protocol.
 * @retval IR_UNSUPPORTED The state is valid, but no appliance codec is selected.
 * @retval IR_BAD_ARGUMENT An argument or state field is invalid.
 */
Ir_Status Ir_GenerateAcFrame(const Ir_AcState* state, Ir_Waveform* waveform);

/**
 * @brief Process one receiver edge from the timer-capture ISR.
 *
 * @param[in] captured_ticks Captured value from the 1 MHz receiver timer.
 * @param[in] pin_is_low Sampled active-low receiver level. Backends that only
 *                       capture rising edges may pass false.
 * @note Call only from the receiver timer interrupt context.
 */
void Ir_CaptureEdgeFromISR(uint32_t captured_ticks, bool pin_is_low);

/**
 * @brief Advance the transmit mark/space state machine from the timer ISR.
 *
 * @note Call only from the transmit-envelope timer interrupt context.
 */
void Ir_TransmitTimerFromISR(void);

#ifdef __cplusplus
}
#endif

#endif /* IR_SUBSYSTEM_H */
