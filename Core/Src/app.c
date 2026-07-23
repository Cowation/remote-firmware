#include "app.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "display_ui.h"
#include "ir_subsystem.h"
#include "platform_integration.h"
#include "power_input.h"
#include "storage_profiles.h"
#include "uart_diag.h"

#define APP_BATTERY_UPDATE_MS 2000u
#define APP_SAVING_VISIBLE_MS 100u
#define APP_RESULT_VISIBLE_MS 1500u
#define APP_STATUS_CAPACITY 32u
#define APP_UART_BUFFER_CAPACITY 192u
#define APP_PROFILE_NAME "IR Actions"
#define APP_BUTTON_RECORD_BYTES 44u
#define APP_WAVEFORM_RECORD_BASE_BYTES 24u
#define APP_WAVEFORM_EDGE_RECORD_BYTES 4u
#define APP_DIAG_TIMING_TOLERANCE_PERCENT 20u
#define APP_DIAG_TIMING_TOLERANCE_FLOOR_US 100u
#define APP_DIAG_CARRIER_TOLERANCE_HZ 2000u
#define APP_FLASH_MIN_BATTERY_PERCENT 5u
#define APP_SLEEP_TIMEOUT_MS 30000u

typedef enum {
  APP_STATE_HOME,
  APP_STATE_RECORDING,
  APP_STATE_SAVING,
  APP_STATE_RESULT,
  APP_STATE_TRANSMITTING,
  APP_STATE_DELETE_CONFIRM,
  APP_STATE_ERROR,
} App_State;

static App_State app_state;
static Storage_ProfileId app_profile_id;
static Storage_Button saved_actions[DISPLAY_MAX_BUTTON_ITEMS];
static Display_ListItem action_items[DISPLAY_MAX_BUTTON_ITEMS];
static size_t action_count;
static Ir_Waveform active_waveform;
static Display_Model display_model;
static Display_Battery display_battery;
static Power_Battery battery_reading;
static Power_Status battery_status;
static uint32_t battery_update_ms;
static uint32_t state_started_ms;
static uint32_t last_activity_ms;
static uint32_t sleep_count;
static bool diagnostic_emit_active;
static bool sleep_requested;
static Storage_ButtonId pending_delete_id;
static char pending_delete_name[STORAGE_BUTTON_NAME_LEN];
static char status_text[APP_STATUS_CAPACITY];
static char uart_buffer[APP_UART_BUFFER_CAPACITY];

static void App_ReportDiagnosticCapture(void);

static const char* App_StateName(App_State state) {
  switch (state) {
    case APP_STATE_HOME:
      return "HOME";
    case APP_STATE_RECORDING:
      return "RECORDING";
    case APP_STATE_SAVING:
      return "SAVING";
    case APP_STATE_RESULT:
      return "RESULT";
    case APP_STATE_TRANSMITTING:
      return "TRANSMITTING";
    case APP_STATE_DELETE_CONFIRM:
      return "DELETE_CONFIRM";
    case APP_STATE_ERROR:
      return "ERROR";
    default:
      return "UNKNOWN";
  }
}

static const char* App_IrStatusName(Ir_Status status) {
  switch (status) {
    case IR_OK:
      return "OK";
    case IR_BUSY:
      return "BUSY";
    case IR_CANCELLED:
      return "CANCELLED";
    case IR_TIMEOUT:
      return "TIMEOUT";
    case IR_BUFFER_FULL:
      return "BUFFER_FULL";
    case IR_UNSUPPORTED:
      return "UNSUPPORTED";
    case IR_BAD_ARGUMENT:
      return "BAD_ARGUMENT";
    case IR_HAL_ERROR:
      return "HAL_ERROR";
    default:
      return "UNKNOWN";
  }
}

static const char* App_StorageStatusName(Storage_Status status) {
  switch (status) {
    case STORAGE_OK:
      return "OK";
    case STORAGE_NOT_FOUND:
      return "NOT_FOUND";
    case STORAGE_FULL:
      return "FULL";
    case STORAGE_CRC_ERROR:
      return "CRC_ERROR";
    case STORAGE_BAD_VERSION:
      return "BAD_VERSION";
    case STORAGE_BAD_ARGUMENT:
      return "BAD_ARGUMENT";
    case STORAGE_FLASH_ERROR:
      return "FLASH_ERROR";
    default:
      return "UNKNOWN";
  }
}

static const char* App_ButtonName(Power_Button button) {
  switch (button) {
    case POWER_BUTTON_UP:
      return "UP";
    case POWER_BUTTON_DOWN:
      return "DOWN";
    case POWER_BUTTON_LEFT:
      return "LEFT";
    case POWER_BUTTON_RIGHT:
      return "RIGHT";
    case POWER_BUTTON_SELECT:
      return "OK";
    case POWER_BUTTON_BACK:
      return "BACK";
    case POWER_BUTTON_POWER:
      return "POWER";
    case POWER_BUTTON_COUNT:
    default:
      return "UNKNOWN";
  }
}

static const char* App_WakeReasonName(Power_WakeReason reason) {
  switch (reason) {
    case POWER_WAKE_BUTTON:
      return "BUTTON";
    case POWER_WAKE_CHARGER:
      return "CHARGER";
    case POWER_WAKE_IR:
      return "IR";
    case POWER_WAKE_RESET:
      return "RESET";
    case POWER_WAKE_UNKNOWN:
    default:
      return "UNKNOWN";
  }
}

static void App_FormatButtonMask(uint32_t mask, char* text, size_t capacity) {
  Power_Button button;
  size_t used = 0u;

  if (capacity == 0u) {
    return;
  }
  text[0] = '\0';
  for (button = POWER_BUTTON_UP; button <= POWER_BUTTON_BACK; ++button) {
    int written;

    if ((mask & POWER_BUTTON_MASK(button)) == 0u) {
      continue;
    }
    written = snprintf(text + used, capacity - used, "%s%s",
                       used == 0u ? "" : "+", App_ButtonName(button));
    if (written < 0 || (size_t)written >= capacity - used) {
      text[capacity - 1u] = '\0';
      return;
    }
    used += (size_t)written;
  }
  if (used == 0u) {
    (void)snprintf(text, capacity, "NONE");
  }
}

static void App_Log(const char* format, ...) {
  va_list arguments;

  va_start(arguments, format);
  (void)vsnprintf(uart_buffer, sizeof(uart_buffer), format, arguments);
  va_end(arguments);
  UartDiag_WriteLine(uart_buffer);
}

static void App_SetStatus(const char* text) {
  if (text == NULL) {
    text = "";
  }
  strncpy(status_text, text, sizeof(status_text) - 1u);
  status_text[sizeof(status_text) - 1u] = '\0';
  Display_Invalidate();
}

static void App_ReturnHome(const char* status) {
  app_state = APP_STATE_HOME;
  state_started_ms = Platform_Millis();
  App_SetStatus(status);
  Display_SetView(DISPLAY_VIEW_HOME);
}

static void App_SetError(const char* message) {
  app_state = APP_STATE_ERROR;
  state_started_ms = Platform_Millis();
  App_SetStatus(message);
  Display_SetView(DISPLAY_VIEW_ERROR);
  App_Log("ERROR %s", message);
}

static void App_SetResult(const char* message) {
  app_state = APP_STATE_RESULT;
  state_started_ms = Platform_Millis();
  App_SetStatus(message);
  Display_SetView(DISPLAY_VIEW_RESULT);
  App_Log("RESULT %s", message);
}

static Storage_Status App_FindOrCreateProfile(void) {
  Storage_Profile profiles[4];
  size_t profile_count = 0u;
  size_t index;
  Storage_Status status = Storage_ListProfiles(
      profiles, sizeof(profiles) / sizeof(profiles[0]), &profile_count);

  if (status != STORAGE_OK) {
    return status;
  }
  for (index = 0u; index < profile_count; ++index) {
    if (profiles[index].type == STORAGE_PROFILE_RAW) {
      app_profile_id = profiles[index].id;
      return STORAGE_OK;
    }
  }

  return Storage_CreateProfile(APP_PROFILE_NAME, STORAGE_PROFILE_RAW,
                               IR_PROTOCOL_RAW, &app_profile_id);
}

static Storage_Status App_RefreshActions(void) {
  size_t index;
  Storage_Status status;

  if (app_profile_id == 0u) {
    status = App_FindOrCreateProfile();
    if (status != STORAGE_OK) {
      return status;
    }
  }

  status = Storage_ListButtons(app_profile_id, saved_actions,
                               DISPLAY_MAX_BUTTON_ITEMS, &action_count);
  if (status != STORAGE_OK) {
    return status;
  }
  for (index = 0u; index < action_count; ++index) {
    action_items[index].id = saved_actions[index].id;
    action_items[index].label = saved_actions[index].name;
  }
  Display_Invalidate();
  return STORAGE_OK;
}

static void App_UpdateDisplayModel(void) {
  display_model.profile_name = APP_PROFILE_NAME;
  display_model.button_name =
      app_state == APP_STATE_DELETE_CONFIRM ? pending_delete_name : "";
  display_model.status_text = status_text;
  display_model.profiles = NULL;
  display_model.profile_count = 0u;
  display_model.buttons = action_items;
  display_model.button_count = action_count;
  display_model.learning = app_state == APP_STATE_RECORDING;
  display_model.transmitting = app_state == APP_STATE_TRANSMITTING;
  display_model.stateful = false;

  display_battery.available = battery_status == POWER_OK;
  display_battery.percent =
      display_battery.available ? battery_reading.percent : 0u;
  display_battery.charging = false;
  display_battery.low =
      display_battery.available && battery_reading.percent <= 15u;
}

static void App_UpdateBattery(uint32_t now_ms, bool force) {
  Power_Battery reading;
  Power_Status previous_status = battery_status;
  Power_Status status;

  if (!force && now_ms - battery_update_ms < APP_BATTERY_UPDATE_MS) {
    return;
  }
  battery_update_ms = now_ms;
  status = PowerInput_ReadBattery(&reading);
  battery_status = status;
  if (status == POWER_OK) {
    bool changed = previous_status != POWER_OK ||
                   reading.percent != battery_reading.percent;

    battery_reading = reading;
    if (changed) {
      App_Log("BATTERY percent=%u voltage_mv=%u", battery_reading.percent,
              battery_reading.voltage_mv);
    }
  } else if (status != previous_status) {
    App_Log("BATTERY unavailable status=%u", (unsigned int)status);
  }
}

static Display_Input App_MapButton(Power_Button button) {
  switch (button) {
    case POWER_BUTTON_UP:
      return DISPLAY_INPUT_UP;
    case POWER_BUTTON_DOWN:
      return DISPLAY_INPUT_DOWN;
    case POWER_BUTTON_LEFT:
      return DISPLAY_INPUT_LEFT;
    case POWER_BUTTON_RIGHT:
      return DISPLAY_INPUT_RIGHT;
    case POWER_BUTTON_SELECT:
      return DISPLAY_INPUT_SELECT;
    case POWER_BUTTON_BACK:
      return DISPLAY_INPUT_BACK;
    case POWER_BUTTON_POWER:
    case POWER_BUTTON_COUNT:
    default:
      return DISPLAY_INPUT_NONE;
  }
}

static void App_HandleButtonEvents(void) {
  Power_ButtonEvent event;

  while (PowerInput_GetButtonEvent(&event)) {
    Display_Input input;

    last_activity_ms = Platform_Millis();
    sleep_requested = false;
    if (event.type == POWER_BUTTON_PRESSED ||
        event.type == POWER_BUTTON_RELEASED) {
      App_Log("BUTTON %s %s time_ms=%lu", App_ButtonName(event.button),
              event.type == POWER_BUTTON_PRESSED ? "PRESS" : "RELEASE",
              (unsigned long)event.time_ms);
    }
    if (event.type != POWER_BUTTON_PRESSED &&
        event.type != POWER_BUTTON_REPEATED) {
      continue;
    }

    input = App_MapButton(event.button);
    if (input != DISPLAY_INPUT_NONE) {
      Display_HandleInput(input);
    }
  }
}

static void App_CancelOperation(void) {
  if (app_state == APP_STATE_RECORDING) {
    Ir_CaptureCancel();
    App_Log("RECORD cancelled");
  } else if (app_state == APP_STATE_TRANSMITTING) {
    Ir_TransmitCancel();
    App_Log("TRANSMIT cancelled emitter=off");
  } else if (app_state == APP_STATE_DELETE_CONFIRM) {
    App_Log("DELETE cancelled action=%lu", (unsigned long)pending_delete_id);
  }
  diagnostic_emit_active = false;
  pending_delete_id = 0u;
  pending_delete_name[0] = '\0';
  App_ReturnHome("CANCELLED");
}

static void App_StartRecording(void) {
  Ir_Status status;

  if (app_state != APP_STATE_HOME && app_state != APP_STATE_RESULT) {
    App_Log("ERR RECORD busy state=%s", App_StateName(app_state));
    return;
  }

  diagnostic_emit_active = false;
  status = Ir_CaptureStart(&active_waveform);
  if (status != IR_OK) {
    App_Log("RECORD start failed status=%s", App_IrStatusName(status));
    App_SetError("RECORD START FAILED");
    return;
  }

  app_state = APP_STATE_RECORDING;
  state_started_ms = Platform_Millis();
  App_SetStatus("WAITING FOR IR");
  Display_SetView(DISPLAY_VIEW_LEARN);
  App_Log("RECORD armed timeout_ms=%u idle_ms=%u", IR_CAPTURE_START_TIMEOUT_MS,
          IR_CAPTURE_IDLE_TIMEOUT_MS);
}

static void App_StartTransmit(Storage_ButtonId button_id) {
  Storage_Status storage_status;
  Ir_Analysis analysis;
  Ir_Status ir_status;

  if (app_state != APP_STATE_HOME && app_state != APP_STATE_RESULT) {
    App_Log("ERR TRANSMIT busy state=%s", App_StateName(app_state));
    return;
  }

  storage_status =
      Storage_LoadWaveform(app_profile_id, button_id, &active_waveform);
  if (storage_status != STORAGE_OK) {
    App_Log("LOAD action=%lu status=%s", (unsigned long)button_id,
            App_StorageStatusName(storage_status));
    App_SetError(storage_status == STORAGE_CRC_ERROR ? "ACTION CRC ERROR"
                                                     : "ACTION LOAD FAILED");
    return;
  }
  ir_status = Ir_Analyze(&active_waveform, &analysis);
  if (ir_status != IR_OK) {
    App_Log("LOAD invalid action=%lu ir=%s", (unsigned long)button_id,
            App_IrStatusName(ir_status));
    App_SetError("INVALID WAVEFORM");
    return;
  }
  ir_status = Ir_Transmit(&active_waveform, 0u);
  if (ir_status != IR_OK) {
    App_Log("TRANSMIT start action=%lu status=%s", (unsigned long)button_id,
            App_IrStatusName(ir_status));
    App_SetError("TRANSMIT START FAILED");
    return;
  }

  app_state = APP_STATE_TRANSMITTING;
  state_started_ms = Platform_Millis();
  App_SetStatus("REPLAYING ACTION");
  Display_SetView(DISPLAY_VIEW_TRANSMIT);
  App_Log("TRANSMIT start action=%lu carrier_hz=%lu edges=%u",
          (unsigned long)button_id, (unsigned long)active_waveform.carrier_hz,
          active_waveform.edge_count);
}

static const Storage_Button* App_FindAction(Storage_ButtonId button_id) {
  size_t index;

  for (index = 0u; index < action_count; ++index) {
    if (saved_actions[index].id == button_id) {
      return &saved_actions[index];
    }
  }
  return NULL;
}

static void App_RequestDelete(Storage_ButtonId button_id) {
  const Storage_Button* button;

  if (app_state != APP_STATE_HOME) {
    App_Log("ERR DELETE busy state=%s", App_StateName(app_state));
    return;
  }
  button = App_FindAction(button_id);
  if (button == NULL) {
    App_Log("ERR DELETE_NOT_FOUND action=%lu", (unsigned long)button_id);
    return;
  }

  pending_delete_id = button_id;
  strncpy(pending_delete_name, button->name, sizeof(pending_delete_name) - 1u);
  pending_delete_name[sizeof(pending_delete_name) - 1u] = '\0';
  app_state = APP_STATE_DELETE_CONFIRM;
  state_started_ms = Platform_Millis();
  App_SetStatus("CONFIRM DELETE");
  Display_SetView(DISPLAY_VIEW_DELETE_CONFIRM);
  App_Log("DELETE confirm action=%lu name=%s", (unsigned long)button_id,
          pending_delete_name);
}

static Storage_Status App_DeleteAction(Storage_ButtonId button_id) {
  Storage_Status status = Storage_DeleteButton(app_profile_id, button_id);

  if (status != STORAGE_OK) {
    App_Log("DELETE failed action=%lu status=%s", (unsigned long)button_id,
            App_StorageStatusName(status));
    return status;
  }
  status = App_RefreshActions();
  if (status != STORAGE_OK) {
    App_Log("DELETE refresh failed action=%lu status=%s",
            (unsigned long)button_id, App_StorageStatusName(status));
    return status;
  }
  App_Log("DELETE ok action=%lu remaining=%lu", (unsigned long)button_id,
          (unsigned long)action_count);
  return STORAGE_OK;
}

static void App_ConfirmDelete(void) {
  Storage_ButtonId button_id = pending_delete_id;
  Storage_Status status;

  if (app_state != APP_STATE_DELETE_CONFIRM || button_id == 0u) {
    App_Log("ERR DELETE_CONFIRM state=%s", App_StateName(app_state));
    return;
  }
  if (battery_status == POWER_OK &&
      battery_reading.percent < APP_FLASH_MIN_BATTERY_PERCENT) {
    pending_delete_id = 0u;
    pending_delete_name[0] = '\0';
    App_Log("DELETE blocked battery=%u%%", battery_reading.percent);
    App_SetError("BATTERY TOO LOW");
    return;
  }

  status = App_DeleteAction(button_id);
  pending_delete_id = 0u;
  pending_delete_name[0] = '\0';
  if (status == STORAGE_OK) {
    App_SetResult("ACTION DELETED");
  } else if (status == STORAGE_NOT_FOUND) {
    App_SetError("ACTION NOT FOUND");
  } else {
    App_SetError("DELETE FAILED");
  }
}

static void App_HandleDisplayActions(void) {
  Display_Action action;

  while (Display_GetAction(&action)) {
    switch (action.type) {
      case DISPLAY_ACTION_START_LEARN:
        App_StartRecording();
        break;
      case DISPLAY_ACTION_TRANSMIT:
        App_StartTransmit(action.item_id);
        break;
      case DISPLAY_ACTION_REQUEST_DELETE:
        App_RequestDelete(action.item_id);
        break;
      case DISPLAY_ACTION_CONFIRM_DELETE:
        App_ConfirmDelete();
        break;
      case DISPLAY_ACTION_CANCEL:
        App_CancelOperation();
        break;
      case DISPLAY_ACTION_NONE:
      default:
        App_Log("ERR unsupported display action=%u", (unsigned int)action.type);
        break;
    }
  }
}

static void App_SaveRecording(void) {
  Storage_Info info;
  Storage_Button button = {0};
  Storage_Status status;
  uint32_t required_bytes =
      APP_BUTTON_RECORD_BYTES + APP_WAVEFORM_RECORD_BASE_BYTES +
      (uint32_t)active_waveform.edge_count * APP_WAVEFORM_EDGE_RECORD_BYTES;

  if (battery_status == POWER_OK &&
      battery_reading.percent < APP_FLASH_MIN_BATTERY_PERCENT) {
    App_Log("SAVE blocked battery=%u%%", battery_reading.percent);
    App_SetError("BATTERY TOO LOW");
    return;
  }
  status = Storage_GetInfo(&info);
  if (status != STORAGE_OK || info.free_bytes < required_bytes) {
    App_Log("SAVE full required=%lu free=%lu", (unsigned long)required_bytes,
            status == STORAGE_OK ? (unsigned long)info.free_bytes : 0ul);
    App_SetError("STORAGE FULL");
    return;
  }

  uint32_t action_number = (uint32_t)action_count + 1u;

  button.type = STORAGE_BUTTON_RAW_WAVEFORM;
  (void)snprintf(button.name, sizeof(button.name), "Action %lu",
                 (unsigned long)action_number);
  status = Storage_SaveButton(app_profile_id, &button);
  if (status == STORAGE_OK) {
    status = Storage_SaveWaveform(app_profile_id, button.id, &active_waveform);
  }
  if (status != STORAGE_OK) {
    if (button.id != 0u) {
      (void)Storage_DeleteButton(app_profile_id, button.id);
    }
    App_Log("SAVE failed status=%s", App_StorageStatusName(status));
    App_SetError(status == STORAGE_FULL ? "STORAGE FULL" : "SAVE FAILED");
    return;
  }

  status = App_RefreshActions();
  if (status != STORAGE_OK) {
    App_Log("SAVE refresh failed status=%s", App_StorageStatusName(status));
    App_SetError("LIST REFRESH FAILED");
    return;
  }
  App_Log("SAVE ok action=%lu carrier_hz=%lu edges=%u",
          (unsigned long)button.id, (unsigned long)active_waveform.carrier_hz,
          active_waveform.edge_count);
  App_SetResult("ACTION SAVED");
}

static void App_ServiceState(uint32_t now_ms) {
  if (app_state == APP_STATE_RECORDING) {
    Ir_Status status = Ir_CapturePoll();

    if (status == IR_BUSY) {
      return;
    }
    if (status != IR_OK) {
      App_Log("RECORD complete status=%s", App_IrStatusName(status));
      if (status == IR_TIMEOUT) {
        App_SetError("NO IR SIGNAL");
      } else if (status == IR_BUFFER_FULL) {
        App_SetError("SIGNAL TOO LONG");
      } else {
        App_SetError("INVALID IR SIGNAL");
      }
      return;
    }

    app_state = APP_STATE_SAVING;
    state_started_ms = now_ms;
    App_SetStatus("WRITING FLASH");
    Display_SetView(DISPLAY_VIEW_SAVING);
    App_Log("RECORD ok carrier_hz=%lu edges=%u",
            (unsigned long)active_waveform.carrier_hz,
            active_waveform.edge_count);
    if (diagnostic_emit_active) {
      App_ReportDiagnosticCapture();
      diagnostic_emit_active = false;
    }
  } else if (app_state == APP_STATE_SAVING &&
             now_ms - state_started_ms >= APP_SAVING_VISIBLE_MS) {
    App_SaveRecording();
  } else if (app_state == APP_STATE_TRANSMITTING) {
    Ir_Status status = Ir_TransmitPoll();

    if (status == IR_BUSY) {
      return;
    }
    if (status == IR_OK) {
      App_Log("TRANSMIT complete emitter=off");
      App_SetResult("TRANSMIT COMPLETE");
    } else if (status == IR_CANCELLED) {
      App_ReturnHome("CANCELLED");
    } else {
      App_Log("TRANSMIT failed status=%s emitter=off",
              App_IrStatusName(status));
      App_SetError("TRANSMIT FAILED");
    }
  } else if (app_state == APP_STATE_RESULT &&
             now_ms - state_started_ms >= APP_RESULT_VISIBLE_MS) {
    App_ReturnHome("READY");
  }
}

static char App_Upper(char value) {
  if (value >= 'a' && value <= 'z') {
    return (char)(value - ('a' - 'A'));
  }
  return value;
}

static void App_Uppercase(char* text) {
  while (*text != '\0') {
    *text = App_Upper(*text);
    ++text;
  }
}

static bool App_ButtonFromToken(const char* token, Power_Button* button) {
  if (strcmp(token, "UP") == 0) {
    *button = POWER_BUTTON_UP;
  } else if (strcmp(token, "DOWN") == 0) {
    *button = POWER_BUTTON_DOWN;
  } else if (strcmp(token, "LEFT") == 0) {
    *button = POWER_BUTTON_LEFT;
  } else if (strcmp(token, "RIGHT") == 0) {
    *button = POWER_BUTTON_RIGHT;
  } else if (strcmp(token, "OK") == 0 || strcmp(token, "SELECT") == 0) {
    *button = POWER_BUTTON_SELECT;
  } else if (strcmp(token, "BACK") == 0) {
    *button = POWER_BUTTON_BACK;
  } else {
    return false;
  }
  return true;
}

static bool App_ParseButtonMask(char* text, uint32_t* mask) {
  char* cursor = text;

  *mask = 0u;
  while (*cursor != '\0') {
    char* token;
    char saved;
    Power_Button button;

    while (*cursor == ' ' || *cursor == '+' || *cursor == ',') {
      ++cursor;
    }
    if (*cursor == '\0') {
      break;
    }
    token = cursor;
    while (*cursor != '\0' && *cursor != ' ' && *cursor != '+' &&
           *cursor != ',') {
      ++cursor;
    }
    saved = *cursor;
    *cursor = '\0';
    if (!App_ButtonFromToken(token, &button)) {
      *cursor = saved;
      return false;
    }
    *mask |= POWER_BUTTON_MASK(button);
    *cursor = saved;
    if (*cursor != '\0') {
      ++cursor;
    }
  }
  return *mask != 0u;
}

static bool App_InjectMask(uint32_t mask, Power_ButtonEventType type) {
  Power_Button button;
  uint32_t now_ms = Platform_Millis();

  for (button = POWER_BUTTON_UP; button < POWER_BUTTON_COUNT; ++button) {
    if ((mask & POWER_BUTTON_MASK(button)) != 0u &&
        !PowerInput_InjectButtonEvent(button, type, now_ms)) {
      return false;
    }
  }
  return true;
}

static void App_InjectButtons(char* text, bool press, bool release) {
  uint32_t mask;

  if (!App_ParseButtonMask(text, &mask)) {
    UartDiag_WriteLine("ERR BUTTON_SYNTAX");
    return;
  }
  if ((press && !App_InjectMask(mask, POWER_BUTTON_PRESSED)) ||
      (release && !App_InjectMask(mask, POWER_BUTTON_RELEASED))) {
    UartDiag_WriteLine("ERR BUTTON_QUEUE_FULL");
    return;
  }
  App_Log("INJECT mask=0x%02lx press=%u release=%u", (unsigned long)mask,
          press ? 1u : 0u, release ? 1u : 0u);
}

static bool App_ParseActionId(const char* text, Storage_ButtonId* button_id) {
  uint32_t value = 0u;

  if (text == NULL || button_id == NULL || *text == '\0') {
    return false;
  }
  while (*text != '\0') {
    uint32_t digit;

    if (*text < '0' || *text > '9') {
      return false;
    }
    digit = (uint32_t)(*text - '0');
    if (value > (UINT32_MAX - digit) / 10u) {
      return false;
    }
    value = value * 10u + digit;
    ++text;
  }
  if (value == 0u) {
    return false;
  }
  *button_id = value;
  return true;
}

static void App_HandleDeleteCommand(char* text) {
  char* confirm;
  Storage_ButtonId button_id;
  Storage_Status status;

  confirm = strchr(text, ' ');
  if (confirm == NULL) {
    UartDiag_WriteLine("ERR DELETE_REQUIRES_CONFIRM");
    return;
  }
  *confirm++ = '\0';
  while (*confirm == ' ') {
    ++confirm;
  }
  if (strcmp(confirm, "CONFIRM") != 0) {
    UartDiag_WriteLine("ERR DELETE_REQUIRES_CONFIRM");
    return;
  }
  if (!App_ParseActionId(text, &button_id)) {
    UartDiag_WriteLine("ERR DELETE_SYNTAX");
    return;
  }
  if (app_state != APP_STATE_HOME && app_state != APP_STATE_RESULT) {
    App_Log("ERR DELETE_BUSY state=%s", App_StateName(app_state));
    return;
  }
  if (battery_status == POWER_OK &&
      battery_reading.percent < APP_FLASH_MIN_BATTERY_PERCENT) {
    UartDiag_WriteLine("ERR BATTERY_TOO_LOW");
    return;
  }

  status = App_DeleteAction(button_id);
  if (status == STORAGE_OK) {
    App_SetResult("ACTION DELETED");
  } else if (status == STORAGE_NOT_FOUND) {
    App_Log("ERR DELETE_NOT_FOUND action=%lu", (unsigned long)button_id);
  } else {
    App_Log("ERR DELETE_FAILED action=%lu status=%s", (unsigned long)button_id,
            App_StorageStatusName(status));
  }
}

static void App_ReportStatus(void) {
  Storage_Info info;
  Storage_Status storage_status = Storage_GetInfo(&info);
  uint32_t now_ms = Platform_Millis();
  uint32_t physical_button_mask = PowerInput_GetPhysicalPressedMask();
  uint32_t injected_button_mask = PowerInput_GetInjectedPressedMask();
  uint32_t button_mask = physical_button_mask | injected_button_mask;

  App_Log("STATUS state=%s actions=%lu capture=%u transmit=%u",
          App_StateName(app_state), (unsigned long)action_count,
          Ir_CaptureIsActive() ? 1u : 0u, Ir_TransmitIsBusy() ? 1u : 0u);
  App_Log("STATUS buttons=0x%02lx physical=0x%02lx injected=0x%02lx",
          (unsigned long)button_mask, (unsigned long)physical_button_mask,
          (unsigned long)injected_button_mask);
  App_Log(
      "STATUS power=AWAKE idle_ms=%lu sleep_after_ms=%u wake=%s "
      "wake_buttons=0x%02lx sleeps=%lu",
      (unsigned long)(now_ms - last_activity_ms), APP_SLEEP_TIMEOUT_MS,
      App_WakeReasonName(PowerInput_GetWakeReason()),
      (unsigned long)PowerInput_GetWakeButtonMask(),
      (unsigned long)sleep_count);
  if (battery_status == POWER_OK) {
    App_Log("STATUS battery=%u%% voltage_mv=%u", battery_reading.percent,
            battery_reading.voltage_mv);
  } else {
    App_Log("STATUS battery=UNAVAILABLE code=%u", (unsigned int)battery_status);
  }
  if (storage_status == STORAGE_OK) {
    App_Log("STATUS storage_used=%lu storage_free=%lu crc_errors=%lu",
            (unsigned long)info.used_bytes, (unsigned long)info.free_bytes,
            (unsigned long)info.crc_errors);
  } else {
    App_Log("STATUS storage=%s", App_StorageStatusName(storage_status));
  }
}

static void App_ReportActions(void) {
  size_t index;

  if (app_state == APP_STATE_RECORDING || app_state == APP_STATE_SAVING ||
      app_state == APP_STATE_TRANSMITTING) {
    UartDiag_WriteLine("ERR ACTIONS_BUSY");
    return;
  }
  App_Log("ACTIONS count=%lu", (unsigned long)action_count);
  for (index = 0u; index < action_count; ++index) {
    Storage_Status status = Storage_LoadWaveform(
        app_profile_id, saved_actions[index].id, &active_waveform);

    if (status == STORAGE_OK) {
      App_Log("ACTION id=%lu name=%s carrier_hz=%lu edges=%u",
              (unsigned long)saved_actions[index].id, saved_actions[index].name,
              (unsigned long)active_waveform.carrier_hz,
              active_waveform.edge_count);
    } else {
      App_Log("ACTION id=%lu name=%s load=%s",
              (unsigned long)saved_actions[index].id, saved_actions[index].name,
              App_StorageStatusName(status));
    }
  }
}

static void App_DelayUs(uint32_t duration_us) {
  uint32_t start = Platform_Micros();

  while ((uint32_t)(Platform_Micros() - start) < duration_us) {
  }
}

static void App_EmitDiagnosticNec(void) {
  const uint32_t data = 0x20DF10EFu;
  uint8_t bit;

  if (app_state != APP_STATE_RECORDING || !Ir_CaptureIsActive()) {
    UartDiag_WriteLine("ERR EMIT_TEST_REQUIRES_ACTIVE_RECORDING");
    return;
  }
  if (Platform_IrCarrierStart(IR_CARRIER_DEFAULT_HZ) != HAL_OK) {
    UartDiag_WriteLine("ERR EMIT_TEST_CARRIER");
    return;
  }

  Platform_IrTxGateSet(true);
  App_DelayUs(9000u);
  Platform_IrTxGateSet(false);
  App_DelayUs(4500u);
  for (bit = 0u; bit < 32u; ++bit) {
    Platform_IrTxGateSet(true);
    App_DelayUs(560u);
    Platform_IrTxGateSet(false);
    App_DelayUs((data & (1u << bit)) != 0u ? 1690u : 560u);
  }
  Platform_IrTxGateSet(true);
  App_DelayUs(560u);
  Platform_IrTxGateSet(false);
  Platform_IrCarrierStop();
  diagnostic_emit_active = true;
  UartDiag_WriteLine("DIAG EMIT_TEST sent carrier_hz=38000 protocol=NEC");
}

static uint32_t App_DiagnosticExpectedDuration(uint16_t edge_index) {
  const uint32_t data = 0x20DF10EFu;

  if (edge_index == 0u) {
    return 9000u;
  }
  if (edge_index == 1u) {
    return 4500u;
  }
  if (edge_index == 66u || (edge_index & 1u) == 0u) {
    return 560u;
  }
  return (data & (1u << ((edge_index - 3u) / 2u))) != 0u ? 1690u : 560u;
}

static void App_ReportDiagnosticCapture(void) {
  uint16_t compared_edges = active_waveform.edge_count;
  uint16_t edge;
  uint32_t max_error_us = 0u;
  uint32_t carrier_error;
  bool passed = active_waveform.edge_count == 67u;

  if (compared_edges > 67u) {
    compared_edges = 67u;
  }
  for (edge = 0u; edge < compared_edges; ++edge) {
    uint32_t expected = App_DiagnosticExpectedDuration(edge);
    uint32_t actual = active_waveform.edges[edge].duration_us;
    uint32_t error = expected > actual ? expected - actual : actual - expected;
    uint32_t tolerance = (expected * APP_DIAG_TIMING_TOLERANCE_PERCENT) / 100u;
    Ir_EdgeType expected_type = (edge & 1u) == 0u ? IR_MARK : IR_SPACE;

    if (tolerance < APP_DIAG_TIMING_TOLERANCE_FLOOR_US) {
      tolerance = APP_DIAG_TIMING_TOLERANCE_FLOOR_US;
    }
    if (error > max_error_us) {
      max_error_us = error;
    }
    if (active_waveform.edges[edge].type != expected_type ||
        error > tolerance) {
      passed = false;
    }
  }

  carrier_error = active_waveform.carrier_hz > IR_CARRIER_DEFAULT_HZ
                      ? active_waveform.carrier_hz - IR_CARRIER_DEFAULT_HZ
                      : IR_CARRIER_DEFAULT_HZ - active_waveform.carrier_hz;
  if (carrier_error > APP_DIAG_CARRIER_TOLERANCE_HZ) {
    passed = false;
  }
  App_Log(
      "DIAG LOOPBACK %s carrier_hz=%lu expected_hz=%u edges=%u/67 "
      "max_error_us=%lu tolerance_percent=%u tolerance_floor_us=%u",
      passed ? "PASS" : "FAIL", (unsigned long)active_waveform.carrier_hz,
      IR_CARRIER_DEFAULT_HZ, active_waveform.edge_count,
      (unsigned long)max_error_us, APP_DIAG_TIMING_TOLERANCE_PERCENT,
      APP_DIAG_TIMING_TOLERANCE_FLOOR_US);
}

static void App_FillStorage(void) {
  unsigned int created = 0u;

  if (app_state != APP_STATE_HOME) {
    UartDiag_WriteLine("ERR FILL_REQUIRES_HOME");
    return;
  }
  if (battery_status == POWER_OK &&
      battery_reading.percent < APP_FLASH_MIN_BATTERY_PERCENT) {
    UartDiag_WriteLine("ERR BATTERY_TOO_LOW");
    return;
  }

  memset(&active_waveform, 0, sizeof(active_waveform));
  active_waveform.carrier_hz = IR_CARRIER_DEFAULT_HZ;
  active_waveform.edge_count = IR_MAX_EDGES;
  active_waveform.protocol = IR_PROTOCOL_RAW;
  for (size_t edge = 0u; edge < IR_MAX_EDGES; ++edge) {
    active_waveform.edges[edge].type = (edge & 1u) == 0u ? IR_MARK : IR_SPACE;
    active_waveform.edges[edge].duration_us = 500u;
  }

  while (created < DISPLAY_MAX_BUTTON_ITEMS) {
    Storage_Info info;
    Storage_Button button = {0};
    Storage_Status status;
    uint32_t required = APP_BUTTON_RECORD_BYTES +
                        APP_WAVEFORM_RECORD_BASE_BYTES +
                        IR_MAX_EDGES * APP_WAVEFORM_EDGE_RECORD_BYTES;

    status = Storage_GetInfo(&info);
    if (status != STORAGE_OK || info.free_bytes < required) {
      App_Log("FILL stopped created=%u status=FULL", created);
      break;
    }
    button.type = STORAGE_BUTTON_RAW_WAVEFORM;
    (void)snprintf(button.name, sizeof(button.name), "Fill %u",
                   (unsigned int)(action_count + created + 1u));
    status = Storage_SaveButton(app_profile_id, &button);
    if (status == STORAGE_OK) {
      status =
          Storage_SaveWaveform(app_profile_id, button.id, &active_waveform);
    }
    if (status != STORAGE_OK) {
      if (button.id != 0u) {
        (void)Storage_DeleteButton(app_profile_id, button.id);
      }
      App_Log("FILL stopped created=%u status=%s", created,
              App_StorageStatusName(status));
      break;
    }
    ++created;
  }
  (void)App_RefreshActions();
  App_Log("FILL complete created=%u actions=%lu", created,
          (unsigned long)action_count);
}

static void App_ReportPlatformTests(void) {
  Platform_TestResult result;
  uint32_t mask = PLATFORM_TEST_CLOCKS | PLATFORM_TEST_GPIO |
                  PLATFORM_TEST_TIMERS | PLATFORM_TEST_SPI | PLATFORM_TEST_I2C |
                  PLATFORM_TEST_FLASH;
  HAL_StatusTypeDef status = Platform_RunTests(mask, &result);

  App_Log("PLATFORM status=%s passed=0x%02lx failed=0x%02lx first=0x%02lx",
          status == HAL_OK ? "OK" : "ERROR", (unsigned long)result.passed_mask,
          (unsigned long)result.failed_mask, (unsigned long)result.first_error);
}

static void App_PrintHelp(void) {
  UartDiag_WriteLine("COMMANDS:");
  UartDiag_WriteLine("  tap UP[+DOWN...] | press ... | release ...");
  UartDiag_WriteLine("  up down left right ok back");
  UartDiag_WriteLine("  status | actions | battery | storage | ir | platform");
  UartDiag_WriteLine("  delete <action-id> CONFIRM");
  UartDiag_WriteLine("  diag loopback | diag emit-test (while recording)");
  UartDiag_WriteLine("  sleep (STOP mode; wake with any physical button)");
  UartDiag_WriteLine("  storage fill CONFIRM | storage format CONFIRM");
  UartDiag_WriteLine("  reset CONFIRM | help");
}

static void App_HandleUartLine(char* line) {
  char* start = line;
  char* end;

  while (*start == ' ') {
    ++start;
  }
  end = start + strlen(start);
  while (end > start && end[-1] == ' ') {
    *--end = '\0';
  }
  App_Uppercase(start);
  if (*start == '\0') {
    return;
  }

  if (strncmp(start, "TAP ", 4u) == 0) {
    App_InjectButtons(start + 4u, true, true);
  } else if (strncmp(start, "PRESS ", 6u) == 0) {
    App_InjectButtons(start + 6u, true, false);
  } else if (strncmp(start, "RELEASE ", 8u) == 0) {
    App_InjectButtons(start + 8u, false, true);
  } else if (strcmp(start, "UP") == 0 || strcmp(start, "DOWN") == 0 ||
             strcmp(start, "LEFT") == 0 || strcmp(start, "RIGHT") == 0 ||
             strcmp(start, "OK") == 0 || strcmp(start, "BACK") == 0) {
    App_InjectButtons(start, true, true);
  } else if (strncmp(start, "DELETE ", 7u) == 0) {
    App_HandleDeleteCommand(start + 7u);
  } else if (strcmp(start, "DELETE") == 0) {
    UartDiag_WriteLine("ERR DELETE_REQUIRES_CONFIRM");
  } else if (strcmp(start, "STATUS") == 0) {
    App_ReportStatus();
  } else if (strcmp(start, "ACTIONS") == 0) {
    App_ReportActions();
  } else if (strcmp(start, "BATTERY") == 0) {
    App_UpdateBattery(Platform_Millis(), true);
    App_ReportStatus();
  } else if (strcmp(start, "STORAGE") == 0) {
    App_ReportStatus();
  } else if (strcmp(start, "IR") == 0) {
    App_Log("IR capture=%u transmit=%u terminal=%s",
            Ir_CaptureIsActive() ? 1u : 0u, Ir_TransmitIsBusy() ? 1u : 0u,
            App_IrStatusName(Ir_TransmitPoll()));
  } else if (strcmp(start, "PLATFORM") == 0) {
    App_ReportPlatformTests();
  } else if (strcmp(start, "DIAG EMIT-TEST") == 0) {
    App_EmitDiagnosticNec();
  } else if (strcmp(start, "DIAG LOOPBACK") == 0) {
    App_StartRecording();
    if (app_state == APP_STATE_RECORDING) {
      App_EmitDiagnosticNec();
    }
  } else if (strcmp(start, "SLEEP") == 0) {
    if (app_state != APP_STATE_HOME) {
      App_Log("ERR SLEEP_BUSY state=%s", App_StateName(app_state));
    } else if (!sleep_requested) {
      sleep_requested = true;
      App_Log(
          "SLEEP requested source=UART mode=STOP_LOW_POWER wake=ALL_BUTTONS");
    }
  } else if (strcmp(start, "STORAGE FILL CONFIRM") == 0) {
    App_FillStorage();
  } else if (strcmp(start, "STORAGE FORMAT CONFIRM") == 0) {
    Storage_Status status;

    if (battery_status == POWER_OK &&
        battery_reading.percent < APP_FLASH_MIN_BATTERY_PERCENT) {
      UartDiag_WriteLine("ERR BATTERY_TOO_LOW");
      return;
    }
    App_CancelOperation();
    status = Storage_Format();
    app_profile_id = 0u;
    action_count = 0u;
    if (status == STORAGE_OK) {
      status = App_RefreshActions();
    }
    App_Log("FORMAT status=%s", App_StorageStatusName(status));
    if (status == STORAGE_OK) {
      App_ReturnHome("STORAGE ERASED");
    } else {
      App_SetError("FORMAT FAILED");
    }
  } else if (strcmp(start, "RESET CONFIRM") == 0) {
    UartDiag_WriteLine("RESETTING");
    UartDiag_Service();
    HAL_Delay(20u);
    NVIC_SystemReset();
  } else if (strcmp(start, "HELP") == 0 || strcmp(start, "?") == 0) {
    App_PrintHelp();
  } else {
    UartDiag_WriteLine("ERR UNKNOWN_COMMAND");
  }
}

static void App_ServiceUart(void) {
  unsigned int processed;

  if (UartDiag_TakeRxOverflow()) {
    UartDiag_WriteLine("ERR UART_RX_OVERFLOW");
  }
  for (processed = 0u; processed < 4u; ++processed) {
    UartDiag_LineStatus status =
        UartDiag_GetLine(uart_buffer, sizeof(uart_buffer));

    if (status == UART_DIAG_LINE_NONE) {
      break;
    }
    if (status == UART_DIAG_LINE_TOO_LONG) {
      UartDiag_WriteLine("ERR LINE_TOO_LONG");
      continue;
    }
    last_activity_ms = Platform_Millis();
    App_HandleUartLine(uart_buffer);
  }
}

static void App_ServiceSleep(void) {
  HAL_StatusTypeDef display_status;
  HAL_StatusTypeDef sleep_status;
  uint32_t now_ms = Platform_Millis();
  uint32_t wake_mask;
  char wake_buttons[48];

  if (!sleep_requested) {
    if (app_state != APP_STATE_HOME ||
        now_ms - last_activity_ms < APP_SLEEP_TIMEOUT_MS) {
      return;
    }
    sleep_requested = true;
    App_Log(
        "SLEEP requested source=INACTIVITY mode=STOP_LOW_POWER "
        "wake=ALL_BUTTONS");
    return;
  }
  if (app_state != APP_STATE_HOME || !UartDiag_IsIdle() || Display_IsBusy()) {
    return;
  }
  if (PowerInput_PrepareSleep() != HAL_OK) {
    sleep_requested = false;
    last_activity_ms = now_ms;
    App_Log("SLEEP deferred reason=BUTTON_OR_EVENT");
    return;
  }

  display_status = Display_PrepareSleep();
  if (display_status != HAL_OK) {
    PowerInput_HandleWake();
    sleep_requested = false;
    last_activity_ms = Platform_Millis();
    App_Log("SLEEP failed stage=DISPLAY status=%u",
            (unsigned int)display_status);
    return;
  }

  sleep_status = Platform_EnterSleep();
  PowerInput_HandleWake();
  wake_mask = PowerInput_GetWakeButtonMask();
  (void)Display_HandleWake();
  sleep_requested = false;
  last_activity_ms = Platform_Millis();

  if (sleep_status == HAL_OK) {
    ++sleep_count;
    App_FormatButtonMask(wake_mask, wake_buttons, sizeof(wake_buttons));
    App_SetStatus("AWAKE");
    App_UpdateBattery(last_activity_ms, true);
    App_Log("WAKE mode=STOP_LOW_POWER reason=%s buttons=%s mask=0x%02lx",
            App_WakeReasonName(PowerInput_GetWakeReason()), wake_buttons,
            (unsigned long)wake_mask);
  } else {
    App_Log("SLEEP aborted status=%s wake_mask=0x%02lx",
            sleep_status == HAL_BUSY ? "BUSY" : "CLOCK_ERROR",
            (unsigned long)wake_mask);
  }
}

void App_Init(void) {
  Storage_Status storage_status;
  uint32_t now_ms = Platform_Millis();

  memset(&display_model, 0, sizeof(display_model));
  memset(&display_battery, 0, sizeof(display_battery));
  memset(&battery_reading, 0, sizeof(battery_reading));
  memset(&active_waveform, 0, sizeof(active_waveform));
  app_profile_id = 0u;
  action_count = 0u;
  app_state = APP_STATE_HOME;
  state_started_ms = now_ms;
  pending_delete_id = 0u;
  pending_delete_name[0] = '\0';
  battery_status = POWER_BAD_ARGUMENT;
  battery_update_ms = now_ms - APP_BATTERY_UPDATE_MS;
  last_activity_ms = now_ms;
  sleep_count = 0u;
  sleep_requested = false;
  App_SetStatus("READY");
  Display_SetView(DISPLAY_VIEW_HOME);

  UartDiag_WriteLine("BOOT remote-firmware");
  storage_status = Storage_Init();
  App_Log("STORAGE init=%s", App_StorageStatusName(storage_status));
  if (storage_status != STORAGE_OK && storage_status != STORAGE_CRC_ERROR &&
      storage_status != STORAGE_BAD_VERSION) {
    App_SetError("STORAGE INIT FAILED");
  } else {
    storage_status = App_RefreshActions();
    if (storage_status != STORAGE_OK) {
      App_SetError("STORAGE LIST FAILED");
    }
  }

  App_UpdateBattery(now_ms, true);
  App_UpdateDisplayModel();
  App_Log("BOOT ready actions=%lu", (unsigned long)action_count);
  UartDiag_WriteLine("Type HELP for UART commands");
}

void App_RunOnce(void) {
  uint32_t now_ms = Platform_Millis();

  UartDiag_Service();
  App_ServiceUart();
  PowerInput_ScanButtons(now_ms);
  App_ServiceState(now_ms);
  App_UpdateBattery(now_ms, false);
  App_UpdateDisplayModel();
  Display_Render(&display_model, &display_battery);
  App_HandleButtonEvents();
  App_HandleDisplayActions();
  UartDiag_Service();
  App_ServiceSleep();
}
