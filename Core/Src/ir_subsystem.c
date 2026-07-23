#include "ir_subsystem.h"

#include <limits.h>
#include <stddef.h>
#include <string.h>

#include "platform_integration.h"

#define IR_TIMER_MODULUS_US 65536u
#define IR_CARRIER_PERIOD_LOWER_US 14u
#define IR_CARRIER_PERIOD_UPPER_US 40u
#define IR_CARRIER_CONTIGUOUS_MAX_US 100u
#define IR_DEFAULT_PERIOD_US 26u
#define IR_PROTOCOL_TOLERANCE_PERCENT 30u
#define IR_FRAME_GAP_MIN_US 10000u
#define IR_REPEAT_GAP_US 40000u
#define IR_RC5_HALF_BIT_US 889u
#define IR_RC5_MAX_HALF_BITS 32u

typedef struct {
  /* Fields written by the capture ISR stay volatile for main-loop polling. */
  volatile bool active;
  volatile bool has_signal;
  volatile Ir_Status terminal_status;
  Ir_Waveform* waveform;
  volatile uint16_t last_capture_ticks;
  volatile uint32_t start_ms;
  volatile uint32_t last_edge_ms;
  volatile uint32_t burst_duration_us;
  volatile uint32_t carrier_period_sum_us;
  volatile uint32_t carrier_period_count;
} Ir_CaptureState;

typedef struct {
  /* Transmission advances asynchronously from TIM2 compare interrupts. */
  volatile bool busy;
  volatile Ir_Status terminal_status;
  const Ir_Waveform* waveform;
  volatile uint16_t edge_index;
  volatile uint8_t repeats_remaining;
  volatile uint32_t remaining_us;
  volatile bool in_repeat_gap;
} Ir_TransmitState;

static Ir_CaptureState capture_state;
static Ir_TransmitState transmit_state;

static bool Ir_DurationMatches(uint32_t actual, uint32_t expected) {
  uint32_t tolerance = (expected * IR_PROTOCOL_TOLERANCE_PERCENT) / 100u;

  if (tolerance < 100u) {
    tolerance = 100u;
  }
  return actual >= expected - tolerance && actual <= expected + tolerance;
}

static bool Ir_WaveformIsValid(const Ir_Waveform* waveform) {
  uint16_t index;

  if (waveform == NULL || waveform->edge_count == 0u ||
      waveform->edge_count > IR_MAX_EDGES ||
      waveform->carrier_hz < IR_CARRIER_MIN_HZ ||
      waveform->carrier_hz > IR_CARRIER_MAX_HZ) {
    return false;
  }

  for (index = 0u; index < waveform->edge_count; ++index) {
    if (waveform->edges[index].duration_us == 0u ||
        (index > 0u &&
         waveform->edges[index].type == waveform->edges[index - 1u].type)) {
      return false;
    }
  }
  return true;
}

static bool Ir_CaptureAppendEdge(Ir_EdgeType type, uint32_t duration_us) {
  Ir_Waveform* waveform = capture_state.waveform;
  uint16_t edge_count;

  if (duration_us == 0u || waveform == NULL) {
    return true;
  }
  if (duration_us > IR_EDGE_DURATION_MAX_US) {
    capture_state.terminal_status = IR_BUFFER_FULL;
    return false;
  }

  edge_count = waveform->edge_count;
  /* Normalize adjacent equal levels so decoders always see mark/space pairs. */
  if (edge_count > 0u && waveform->edges[edge_count - 1u].type == type) {
    uint32_t previous = waveform->edges[edge_count - 1u].duration_us;

    if (duration_us > IR_EDGE_DURATION_MAX_US - previous) {
      capture_state.terminal_status = IR_BUFFER_FULL;
      return false;
    }
    waveform->edges[edge_count - 1u].duration_us = previous + duration_us;
    return true;
  }

  if (edge_count >= IR_MAX_EDGES) {
    capture_state.terminal_status = IR_BUFFER_FULL;
    return false;
  }
  waveform->edges[edge_count].type = type;
  waveform->edges[edge_count].duration_us = duration_us;
  waveform->edge_count = edge_count + 1u;
  return true;
}

static uint32_t Ir_CapturePeriodUs(void) {
  if (capture_state.carrier_period_count == 0u) {
    return IR_DEFAULT_PERIOD_US;
  }
  return (capture_state.carrier_period_sum_us +
          capture_state.carrier_period_count / 2u) /
         capture_state.carrier_period_count;
}

static uint32_t Ir_ReconstructCaptureDelta(uint16_t current_ticks,
                                           uint32_t now_ms) {
  uint32_t delta = (uint16_t)(current_ticks - capture_state.last_capture_ticks);
  uint32_t elapsed_ms = now_ms - capture_state.last_edge_ms;

  if (elapsed_ms >= 50u) {
    uint32_t approximate_us = elapsed_ms * 1000u;

    /* Recover full 16-bit TIM2 wraps using the coarser millisecond clock. */
    if (approximate_us > delta + IR_TIMER_MODULUS_US / 2u) {
      uint32_t wrap_count =
          (approximate_us - delta + IR_TIMER_MODULUS_US / 2u) /
          IR_TIMER_MODULUS_US;
      delta += wrap_count * IR_TIMER_MODULUS_US;
    }
  }
  return delta;
}

static bool Ir_DecodeNec(const Ir_Waveform* waveform, Ir_Analysis* analysis) {
  uint32_t data = 0u;
  uint8_t address_low;
  uint8_t address_high;
  uint8_t command;
  uint8_t command_inverse;
  uint16_t bit;

  /* NEC repeat frames contain only a leader, shortened space, and final mark. */
  if (waveform->edge_count >= 3u && waveform->edges[0].type == IR_MARK &&
      waveform->edges[1].type == IR_SPACE &&
      waveform->edges[2].type == IR_MARK &&
      Ir_DurationMatches(waveform->edges[0].duration_us, 9000u) &&
      Ir_DurationMatches(waveform->edges[1].duration_us, 2250u) &&
      Ir_DurationMatches(waveform->edges[2].duration_us, 560u)) {
    analysis->protocol = IR_PROTOCOL_NEC;
    analysis->repeat = true;
    return true;
  }

  if (waveform->edge_count < 67u || waveform->edges[0].type != IR_MARK ||
      waveform->edges[1].type != IR_SPACE ||
      !Ir_DurationMatches(waveform->edges[0].duration_us, 9000u) ||
      !Ir_DurationMatches(waveform->edges[1].duration_us, 4500u)) {
    return false;
  }

  /* NEC transmits all four data bytes least-significant bit first. */
  for (bit = 0u; bit < 32u; ++bit) {
    const Ir_Edge* mark = &waveform->edges[2u + bit * 2u];
    const Ir_Edge* space = &waveform->edges[3u + bit * 2u];

    if (mark->type != IR_MARK || space->type != IR_SPACE ||
        !Ir_DurationMatches(mark->duration_us, 560u)) {
      return false;
    }
    if (Ir_DurationMatches(space->duration_us, 1690u)) {
      data |= 1u << bit;
    } else if (!Ir_DurationMatches(space->duration_us, 560u)) {
      return false;
    }
  }

  if (waveform->edges[66].type != IR_MARK ||
      !Ir_DurationMatches(waveform->edges[66].duration_us, 560u)) {
    return false;
  }

  address_low = (uint8_t)data;
  address_high = (uint8_t)(data >> 8);
  command = (uint8_t)(data >> 16);
  command_inverse = (uint8_t)(data >> 24);
  if ((uint8_t)(command ^ command_inverse) != 0xFFu) {
    return false;
  }

  analysis->protocol = IR_PROTOCOL_NEC;
  analysis->decoded = true;
  analysis->bit_count = 32u;
  analysis->command = command;
  if ((uint8_t)(address_low ^ address_high) == 0xFFu) {
    analysis->address = address_low;
  } else {
    analysis->address = (uint32_t)address_low | ((uint32_t)address_high << 8);
  }
  return true;
}

static uint16_t Ir_FirstFrameEdgeCount(const Ir_Waveform* waveform) {
  uint16_t index;

  for (index = 1u; index < waveform->edge_count; ++index) {
    if (waveform->edges[index].type == IR_SPACE &&
        waveform->edges[index].duration_us >= IR_FRAME_GAP_MIN_US) {
      return index;
    }
  }
  return waveform->edge_count;
}

static bool Ir_DecodeSirc(const Ir_Waveform* waveform, Ir_Analysis* analysis) {
  uint16_t frame_edge_count = Ir_FirstFrameEdgeCount(waveform);
  uint16_t bit_count;
  uint16_t bit;
  uint32_t data = 0u;

  if (frame_edge_count < 25u ||
      !Ir_DurationMatches(waveform->edges[0].duration_us, 2400u) ||
      !Ir_DurationMatches(waveform->edges[1].duration_us, 600u)) {
    return false;
  }

  /* SIRC uses pulse-width marks and supports 12-, 15-, and 20-bit frames. */
  bit_count = (uint16_t)((frame_edge_count - 1u) / 2u);
  if (bit_count != 12u && bit_count != 15u && bit_count != 20u) {
    return false;
  }

  for (bit = 0u; bit < bit_count; ++bit) {
    uint16_t mark_index = 2u + bit * 2u;
    const Ir_Edge* mark = &waveform->edges[mark_index];

    if (mark->type != IR_MARK) {
      return false;
    }
    if (Ir_DurationMatches(mark->duration_us, 1200u)) {
      data |= 1u << bit;
    } else if (!Ir_DurationMatches(mark->duration_us, 600u)) {
      return false;
    }

    if (bit + 1u < bit_count) {
      const Ir_Edge* space = &waveform->edges[mark_index + 1u];

      if (space->type != IR_SPACE ||
          !Ir_DurationMatches(space->duration_us, 600u)) {
        return false;
      }
    }
  }

  analysis->protocol = IR_PROTOCOL_SONY_SIRC;
  analysis->decoded = true;
  analysis->bit_count = bit_count;
  analysis->command = data & 0x7Fu;
  analysis->address = data >> 7;
  return true;
}

static bool Ir_TryDecodeRc5Levels(const Ir_EdgeType* levels,
                                  uint16_t half_count, Ir_Analysis* analysis) {
  uint32_t data = 0u;
  uint16_t bit;

  if (half_count != 28u) {
    return false;
  }
  for (bit = 0u; bit < 14u; ++bit) {
    Ir_EdgeType first = levels[bit * 2u];
    Ir_EdgeType second = levels[bit * 2u + 1u];

    if (first == second) {
      return false;
    }
    data <<= 1;
    if (first == IR_SPACE && second == IR_MARK) {
      data |= 1u;
    }
  }

  if ((data & (1u << 13)) == 0u) {
    return false;
  }

  analysis->protocol = IR_PROTOCOL_RC5;
  analysis->decoded = true;
  analysis->bit_count = 14u;
  analysis->address = (data >> 6) & 0x1Fu;
  analysis->command = data & 0x3Fu;
  if ((data & (1u << 12)) == 0u) {
    analysis->command |= 0x40u;
  }
  return true;
}

static bool Ir_DecodeRc5(const Ir_Waveform* waveform, Ir_Analysis* analysis) {
  Ir_EdgeType levels[IR_RC5_MAX_HALF_BITS];
  Ir_EdgeType with_prefix[28];
  uint16_t frame_edge_count = Ir_FirstFrameEdgeCount(waveform);
  uint16_t half_count = 0u;
  uint16_t edge;

  /* Expand each run into Manchester half-bits before decoding 14 data bits. */
  for (edge = 0u; edge < frame_edge_count; ++edge) {
    uint32_t duration = waveform->edges[edge].duration_us;
    uint32_t units = (duration + IR_RC5_HALF_BIT_US / 2u) / IR_RC5_HALF_BIT_US;
    uint32_t unit;

    if ((units != 1u && units != 2u) ||
        !Ir_DurationMatches(duration, units * IR_RC5_HALF_BIT_US) ||
        half_count + units > IR_RC5_MAX_HALF_BITS) {
      return false;
    }
    for (unit = 0u; unit < units; ++unit) {
      levels[half_count++] = waveform->edges[edge].type;
    }
  }

  if (Ir_TryDecodeRc5Levels(levels, half_count, analysis)) {
    return true;
  }
  if (half_count == 27u) {
    uint16_t index;

    /* A capture can start after RC5's leading idle half-bit; restore it. */
    with_prefix[0] = IR_SPACE;
    for (index = 0u; index < half_count; ++index) {
      with_prefix[index + 1u] = levels[index];
    }
    if (Ir_TryDecodeRc5Levels(with_prefix, 28u, analysis)) {
      return true;
    }
  }
  return false;
}

static void Ir_TransmitFinish(Ir_Status status) {
  Platform_IrTimingStop();
  Platform_IrTxGateSet(false);
  Platform_IrCarrierStop();
  transmit_state.terminal_status = status;
  transmit_state.busy = false;
  transmit_state.waveform = NULL;
}

static bool Ir_TransmitScheduleRemaining(void) {
  uint32_t delay_us = transmit_state.remaining_us;

  /* Split long spaces because TIM2 is a 16-bit, 1 MHz scheduler. */
  if (delay_us > PLATFORM_IR_TIMING_MAX_US) {
    delay_us = PLATFORM_IR_TIMING_MAX_US;
  }
  transmit_state.remaining_us -= delay_us;
  if (Platform_IrTimingSchedule(delay_us) != HAL_OK) {
    Ir_TransmitFinish(IR_HAL_ERROR);
    return false;
  }
  return true;
}

static bool Ir_TransmitStartCurrentEdge(void) {
  const Ir_Edge* edge =
      &transmit_state.waveform->edges[transmit_state.edge_index];

  Platform_IrTxGateSet(edge->type == IR_MARK);
  transmit_state.remaining_us = edge->duration_us;
  return Ir_TransmitScheduleRemaining();
}

void Ir_Init(void) {
  memset(&capture_state, 0, sizeof(capture_state));
  memset(&transmit_state, 0, sizeof(transmit_state));
  capture_state.terminal_status = IR_OK;
  transmit_state.terminal_status = IR_OK;
  Platform_IrCaptureStop();
  Platform_IrTimingStop();
  Platform_IrTxGateSet(false);
  Platform_IrCarrierStop();
}

Ir_Status Ir_CaptureStart(Ir_Waveform* waveform) {
  if (waveform == NULL) {
    return IR_BAD_ARGUMENT;
  }
  if (capture_state.active || transmit_state.busy) {
    return IR_BUSY;
  }

  memset(waveform, 0, sizeof(*waveform));
  waveform->carrier_hz = IR_CARRIER_DEFAULT_HZ;
  waveform->protocol = IR_PROTOCOL_RAW;
  memset(&capture_state, 0, sizeof(capture_state));
  capture_state.waveform = waveform;
  capture_state.start_ms = Platform_Millis();
  capture_state.last_edge_ms = capture_state.start_ms;
  capture_state.terminal_status = IR_BUSY;
  capture_state.active = true;

  if (Platform_IrCaptureStart() != HAL_OK) {
    capture_state.active = false;
    capture_state.waveform = NULL;
    capture_state.terminal_status = IR_HAL_ERROR;
    return IR_HAL_ERROR;
  }
  return IR_OK;
}

Ir_Status Ir_CapturePoll(void) {
  uint32_t now_ms;

  if (!capture_state.active) {
    return capture_state.terminal_status;
  }
  if (capture_state.terminal_status != IR_BUSY) {
    Ir_Status status = capture_state.terminal_status;

    Platform_IrCaptureStop();
    capture_state.active = false;
    capture_state.waveform = NULL;
    return status;
  }

  now_ms = Platform_Millis();
  if (!capture_state.has_signal &&
      now_ms - capture_state.start_ms >= IR_CAPTURE_START_TIMEOUT_MS) {
    Platform_IrCaptureStop();
    capture_state.active = false;
    capture_state.waveform = NULL;
    capture_state.terminal_status = IR_TIMEOUT;
    return IR_TIMEOUT;
  }
  if (capture_state.has_signal &&
      now_ms - capture_state.last_edge_ms >= IR_CAPTURE_IDLE_TIMEOUT_MS) {
    return Ir_CaptureStop();
  }
  return IR_BUSY;
}

Ir_Status Ir_CaptureStop(void) {
  Ir_Waveform* waveform;
  Ir_Analysis analysis;
  uint32_t carrier_hz;

  if (!capture_state.active) {
    return IR_BAD_ARGUMENT;
  }

  Platform_IrCaptureStop();
  capture_state.active = false;
  waveform = capture_state.waveform;
  if (capture_state.terminal_status != IR_BUSY) {
    Ir_Status status = capture_state.terminal_status;

    capture_state.waveform = NULL;
    return status;
  }
  if (!capture_state.has_signal || waveform == NULL) {
    capture_state.waveform = NULL;
    capture_state.terminal_status = IR_TIMEOUT;
    return IR_TIMEOUT;
  }

  /* The last rising edge starts one final carrier period not yet accumulated. */
  if (!Ir_CaptureAppendEdge(
          IR_MARK, capture_state.burst_duration_us + Ir_CapturePeriodUs())) {
    capture_state.waveform = NULL;
    return IR_BUFFER_FULL;
  }
  if (capture_state.carrier_period_count == 0u ||
      capture_state.carrier_period_sum_us == 0u) {
    capture_state.waveform = NULL;
    capture_state.terminal_status = IR_UNSUPPORTED;
    return IR_UNSUPPORTED;
  }

  /* Average all accepted carrier periods to reduce individual edge jitter. */
  carrier_hz =
      (uint32_t)(((uint64_t)capture_state.carrier_period_count * 1000000u +
                  capture_state.carrier_period_sum_us / 2u) /
                 capture_state.carrier_period_sum_us);
  if (carrier_hz < IR_CARRIER_MIN_HZ || carrier_hz > IR_CARRIER_MAX_HZ) {
    capture_state.waveform = NULL;
    capture_state.terminal_status = IR_UNSUPPORTED;
    return IR_UNSUPPORTED;
  }
  waveform->carrier_hz = carrier_hz;
  if (Ir_Analyze(waveform, &analysis) == IR_OK) {
    waveform->protocol = analysis.protocol;
  }

  capture_state.waveform = NULL;
  capture_state.terminal_status = IR_OK;
  return IR_OK;
}

void Ir_CaptureCancel(void) {
  if (!capture_state.active) {
    return;
  }
  Platform_IrCaptureStop();
  capture_state.active = false;
  capture_state.waveform = NULL;
  capture_state.terminal_status = IR_CANCELLED;
}

bool Ir_CaptureIsActive(void) { return capture_state.active; }

Ir_Status Ir_Analyze(const Ir_Waveform* waveform, Ir_Analysis* analysis) {
  uint16_t index;

  if (analysis == NULL || !Ir_WaveformIsValid(waveform)) {
    return IR_BAD_ARGUMENT;
  }

  memset(analysis, 0, sizeof(*analysis));
  analysis->carrier_hz = waveform->carrier_hz;
  analysis->frame_count = 1u;
  analysis->protocol = IR_PROTOCOL_RAW;
  for (index = 1u; index + 1u < waveform->edge_count; ++index) {
    if (waveform->edges[index].type == IR_SPACE &&
        waveform->edges[index].duration_us >= IR_FRAME_GAP_MIN_US) {
      ++analysis->frame_count;
    }
  }

  /* Preserve valid unknown signals as raw data so they can still be replayed. */
  if (!Ir_DecodeNec(waveform, analysis) && !Ir_DecodeSirc(waveform, analysis) &&
      !Ir_DecodeRc5(waveform, analysis)) {
    analysis->likely_stateful = waveform->edge_count >= 100u;
  }
  return IR_OK;
}

Ir_Status Ir_Transmit(const Ir_Waveform* waveform, uint8_t repeat_count) {
  if (!Ir_WaveformIsValid(waveform)) {
    return IR_BAD_ARGUMENT;
  }
  if (transmit_state.busy || capture_state.active) {
    return IR_BUSY;
  }
  if (Platform_IrCarrierStart(waveform->carrier_hz) != HAL_OK) {
    return IR_HAL_ERROR;
  }

  transmit_state.waveform = waveform;
  transmit_state.edge_index = 0u;
  transmit_state.repeats_remaining = repeat_count;
  transmit_state.remaining_us = 0u;
  transmit_state.in_repeat_gap = false;
  transmit_state.terminal_status = IR_BUSY;
  transmit_state.busy = true;
  if (!Ir_TransmitStartCurrentEdge()) {
    return IR_HAL_ERROR;
  }
  return IR_OK;
}

bool Ir_TransmitIsBusy(void) { return transmit_state.busy; }

Ir_Status Ir_TransmitPoll(void) {
  return transmit_state.busy ? IR_BUSY : transmit_state.terminal_status;
}

void Ir_TransmitCancel(void) {
  if (transmit_state.busy) {
    Ir_TransmitFinish(IR_CANCELLED);
  }
}

Ir_Status Ir_GenerateAcFrame(const Ir_AcState* state, Ir_Waveform* waveform) {
  if (state == NULL || waveform == NULL || state->mode > IR_AC_FAN ||
      state->fan > IR_FAN_HIGH || state->temperature_c < 16 ||
      state->temperature_c > 30) {
    return IR_BAD_ARGUMENT;
  }

  memset(waveform, 0, sizeof(*waveform));
  waveform->carrier_hz = IR_CARRIER_DEFAULT_HZ;
  waveform->protocol = IR_PROTOCOL_STATEFUL_AC;
  return IR_UNSUPPORTED;
}

void Ir_CaptureEdgeFromISR(uint32_t captured_ticks, bool pin_is_low) {
  uint16_t current_ticks = (uint16_t)captured_ticks;
  uint32_t now_ms;
  uint32_t delta_us;

  (void)pin_is_low;
  if (!capture_state.active || capture_state.terminal_status != IR_BUSY) {
    return;
  }

  now_ms = Platform_Millis();
  if (!capture_state.has_signal) {
    capture_state.has_signal = true;
    capture_state.last_capture_ticks = current_ticks;
    capture_state.last_edge_ms = now_ms;
    return;
  }

  delta_us = Ir_ReconstructCaptureDelta(current_ticks, now_ms);
  if (delta_us == 0u) {
    return;
  }

  /* Short deltas are carrier cycles; a long delta separates two bursts. */
  if (delta_us <= IR_CARRIER_CONTIGUOUS_MAX_US) {
    uint32_t estimated_period = Ir_CapturePeriodUs();
    uint32_t cycles;
    uint32_t candidate_period;

    if (capture_state.carrier_period_count == 0u &&
        delta_us > IR_CARRIER_PERIOD_UPPER_US) {
      capture_state.last_capture_ticks = current_ticks;
      capture_state.last_edge_ms = now_ms;
      return;
    }
    cycles = capture_state.carrier_period_count == 0u
                 ? 1u
                 : (delta_us + estimated_period / 2u) / estimated_period;
    if (cycles == 0u) {
      cycles = 1u;
    }
    candidate_period = (delta_us + cycles / 2u) / cycles;
    if (candidate_period < IR_CARRIER_PERIOD_LOWER_US ||
        candidate_period > IR_CARRIER_PERIOD_UPPER_US) {
      return;
    }
    capture_state.carrier_period_sum_us += delta_us;
    capture_state.carrier_period_count += cycles;
    capture_state.burst_duration_us += delta_us;
  } else {
    uint32_t period_us = Ir_CapturePeriodUs();
    uint32_t space_us = delta_us > period_us ? delta_us - period_us : 1u;

    if (!Ir_CaptureAppendEdge(IR_MARK,
                              capture_state.burst_duration_us + period_us) ||
        !Ir_CaptureAppendEdge(IR_SPACE, space_us)) {
      return;
    }
    capture_state.burst_duration_us = 0u;
  }

  capture_state.last_capture_ticks = current_ticks;
  capture_state.last_edge_ms = now_ms;
}

void Ir_TransmitTimerFromISR(void) {
  const Ir_Waveform* waveform;

  if (!transmit_state.busy || transmit_state.waveform == NULL) {
    Platform_IrTimingStop();
    return;
  }
  /* Finish any timer-sized chunks before advancing to the next edge. */
  if (transmit_state.remaining_us > 0u) {
    (void)Ir_TransmitScheduleRemaining();
    return;
  }

  waveform = transmit_state.waveform;
  if (transmit_state.in_repeat_gap) {
    transmit_state.in_repeat_gap = false;
    transmit_state.edge_index = 0u;
    (void)Ir_TransmitStartCurrentEdge();
    return;
  }

  ++transmit_state.edge_index;
  if (transmit_state.edge_index < waveform->edge_count) {
    (void)Ir_TransmitStartCurrentEdge();
    return;
  }

  if (transmit_state.repeats_remaining == 0u) {
    Ir_TransmitFinish(IR_OK);
    return;
  }

  /* Add a safe inter-frame gap only when the waveform ends in a mark. */
  --transmit_state.repeats_remaining;
  Platform_IrTxGateSet(false);
  if (waveform->edges[waveform->edge_count - 1u].type == IR_SPACE) {
    transmit_state.edge_index = 0u;
    (void)Ir_TransmitStartCurrentEdge();
  } else {
    transmit_state.in_repeat_gap = true;
    transmit_state.remaining_us = IR_REPEAT_GAP_US;
    (void)Ir_TransmitScheduleRemaining();
  }
}
