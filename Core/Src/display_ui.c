#include "display_ui.h"

#include <string.h>

#include "main.h"
#include "spi.h"

/*
 * Common 1.14-inch 240x135 ST7789 modules use these landscape offsets. Keep
 * them in one place because clone modules occasionally need different values.
 */
#ifndef DISPLAY_X_OFFSET
#define DISPLAY_X_OFFSET 40u
#endif
#ifndef DISPLAY_Y_OFFSET
#define DISPLAY_Y_OFFSET 53u
#endif

#define DISPLAY_CMD_SWRESET 0x01u
#define DISPLAY_CMD_SLPIN 0x10u
#define DISPLAY_CMD_SLPOUT 0x11u
#define DISPLAY_CMD_INVON 0x21u
#define DISPLAY_CMD_DISPOFF 0x28u
#define DISPLAY_CMD_NORON 0x13u
#define DISPLAY_CMD_DISPON 0x29u

#define DISPLAY_MADCTL_MY 0x80u
#define DISPLAY_MADCTL_MX 0x40u
#define DISPLAY_MADCTL_MV 0x20u
#define DISPLAY_MADCTL_BGR 0x08u

#define UI_STRIPE_HEIGHT 4u
#define UI_MAX_COMMANDS 28u
#define UI_TEXT_CAPACITY 32u

#define COLOR_BLACK DISPLAY_RGB565(0, 0, 0)
#define COLOR_WHITE DISPLAY_RGB565(255, 255, 255)
#define COLOR_NAVY DISPLAY_RGB565(8, 22, 42)
#define COLOR_BLUE DISPLAY_RGB565(30, 120, 210)
#define COLOR_CYAN DISPLAY_RGB565(45, 205, 220)
#define COLOR_GREEN DISPLAY_RGB565(45, 200, 110)
#define COLOR_YELLOW DISPLAY_RGB565(250, 190, 45)
#define COLOR_RED DISPLAY_RGB565(235, 65, 70)
#define COLOR_GREY DISPLAY_RGB565(105, 120, 135)
#define COLOR_DARK_GREY DISPLAY_RGB565(30, 43, 58)

typedef enum {
  UI_COMMAND_RECT,
  UI_COMMAND_TEXT,
  UI_COMMAND_BATTERY,
} Ui_CommandType;

typedef struct {
  Ui_CommandType type;
  int16_t x;
  int16_t y;
  uint16_t width;
  uint16_t height;
  Display_Color foreground;
  Display_Color background;
  const char* text;
  uint8_t scale;
  uint8_t value;
  bool flag;
} Ui_Command;

typedef struct {
  uint32_t id;
  char label[UI_TEXT_CAPACITY];
} Ui_ListItem;

typedef struct {
  char profile_name[UI_TEXT_CAPACITY];
  char button_name[UI_TEXT_CAPACITY];
  char status_text[UI_TEXT_CAPACITY];
  bool learning;
  bool transmitting;
  bool stateful;
  bool ac_power;
  int8_t temperature_c;
  uint8_t ac_mode;
  uint8_t fan_level;
  bool swing;
  Display_Battery battery;
  Ui_ListItem profiles[DISPLAY_MAX_PROFILE_ITEMS];
  size_t profile_count;
  Ui_ListItem buttons[DISPLAY_MAX_BUTTON_ITEMS];
  size_t button_count;
} Ui_Snapshot;

static Display_View current_view = DISPLAY_VIEW_HOME;
static Display_Rotation current_rotation = DISPLAY_ROTATION_90;
static volatile bool dma_active;
static bool initialized;
static bool sleeping;
static bool redraw_requested = true;
static bool rendering;
static bool test_pattern;
static uint16_t render_y;
static uint8_t selected_item;
static uint8_t list_start;
static Ui_Snapshot snapshot;
static Ui_Snapshot next_snapshot;
static Display_Action pending_action;
static Ui_Command commands[UI_MAX_COMMANDS];
static size_t command_count;
static Display_Color tile_pixels[DISPLAY_DMA_MAX_PIXELS];
static uint8_t dma_bytes[DISPLAY_DMA_MAX_PIXELS * 2u];
static char battery_text[5];

/* 5x7 ASCII glyphs, columns stored least-significant pixel at the top. */
static const uint8_t font_5x7[96][5] = {
    {0, 0, 0, 0, 0},
    {0, 0, 0x5f, 0, 0},
    {0, 7, 0, 7, 0},
    {0x14, 0x7f, 0x14, 0x7f, 0x14},
    {0x24, 0x2a, 0x7f, 0x2a, 0x12},
    {0x23, 0x13, 8, 0x64, 0x62},
    {0x36, 0x49, 0x55, 0x22, 0x50},
    {0, 5, 3, 0, 0},
    {0, 0x1c, 0x22, 0x41, 0},
    {0, 0x41, 0x22, 0x1c, 0},
    {0x14, 8, 0x3e, 8, 0x14},
    {8, 8, 0x3e, 8, 8},
    {0, 0x50, 0x30, 0, 0},
    {8, 8, 8, 8, 8},
    {0, 0x60, 0x60, 0, 0},
    {0x20, 0x10, 8, 4, 2},
    {0x3e, 0x51, 0x49, 0x45, 0x3e},
    {0, 0x42, 0x7f, 0x40, 0},
    {0x42, 0x61, 0x51, 0x49, 0x46},
    {0x21, 0x41, 0x45, 0x4b, 0x31},
    {0x18, 0x14, 0x12, 0x7f, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39},
    {0x3c, 0x4a, 0x49, 0x49, 0x30},
    {1, 0x71, 9, 5, 3},
    {0x36, 0x49, 0x49, 0x49, 0x36},
    {6, 0x49, 0x49, 0x29, 0x1e},
    {0, 0x36, 0x36, 0, 0},
    {0, 0x56, 0x36, 0, 0},
    {8, 0x14, 0x22, 0x41, 0},
    {0x14, 0x14, 0x14, 0x14, 0x14},
    {0, 0x41, 0x22, 0x14, 8},
    {2, 1, 0x51, 9, 6},
    {0x32, 0x49, 0x79, 0x41, 0x3e},
    {0x7e, 0x11, 0x11, 0x11, 0x7e},
    {0x7f, 0x49, 0x49, 0x49, 0x36},
    {0x3e, 0x41, 0x41, 0x41, 0x22},
    {0x7f, 0x41, 0x41, 0x22, 0x1c},
    {0x7f, 0x49, 0x49, 0x49, 0x41},
    {0x7f, 9, 9, 9, 1},
    {0x3e, 0x41, 0x49, 0x49, 0x7a},
    {0x7f, 8, 8, 8, 0x7f},
    {0, 0x41, 0x7f, 0x41, 0},
    {0x20, 0x40, 0x41, 0x3f, 1},
    {0x7f, 8, 0x14, 0x22, 0x41},
    {0x7f, 0x40, 0x40, 0x40, 0x40},
    {0x7f, 2, 0x0c, 2, 0x7f},
    {0x7f, 4, 8, 0x10, 0x7f},
    {0x3e, 0x41, 0x41, 0x41, 0x3e},
    {0x7f, 9, 9, 9, 6},
    {0x3e, 0x41, 0x51, 0x21, 0x5e},
    {0x7f, 9, 0x19, 0x29, 0x46},
    {0x46, 0x49, 0x49, 0x49, 0x31},
    {1, 1, 0x7f, 1, 1},
    {0x3f, 0x40, 0x40, 0x40, 0x3f},
    {0x1f, 0x20, 0x40, 0x20, 0x1f},
    {0x3f, 0x40, 0x38, 0x40, 0x3f},
    {0x63, 0x14, 8, 0x14, 0x63},
    {7, 8, 0x70, 8, 7},
    {0x61, 0x51, 0x49, 0x45, 0x43},
    {0, 0x7f, 0x41, 0x41, 0},
    {2, 4, 8, 0x10, 0x20},
    {0, 0x41, 0x41, 0x7f, 0},
    {4, 2, 1, 2, 4},
    {0x40, 0x40, 0x40, 0x40, 0x40},
    {0, 1, 2, 4, 0},
    {0x20, 0x54, 0x54, 0x54, 0x78},
    {0x7f, 0x48, 0x44, 0x44, 0x38},
    {0x38, 0x44, 0x44, 0x44, 0x20},
    {0x38, 0x44, 0x44, 0x48, 0x7f},
    {0x38, 0x54, 0x54, 0x54, 0x18},
    {8, 0x7e, 9, 1, 2},
    {0x0c, 0x52, 0x52, 0x52, 0x3e},
    {0x7f, 8, 4, 4, 0x78},
    {0, 0x44, 0x7d, 0x40, 0},
    {0x20, 0x40, 0x44, 0x3d, 0},
    {0x7f, 0x10, 0x28, 0x44, 0},
    {0, 0x41, 0x7f, 0x40, 0},
    {0x7c, 4, 0x18, 4, 0x78},
    {0x7c, 8, 4, 4, 0x78},
    {0x38, 0x44, 0x44, 0x44, 0x38},
    {0x7c, 0x14, 0x14, 0x14, 8},
    {8, 0x14, 0x14, 0x18, 0x7c},
    {0x7c, 8, 4, 4, 8},
    {0x48, 0x54, 0x54, 0x54, 0x20},
    {4, 0x3f, 0x44, 0x40, 0x20},
    {0x3c, 0x40, 0x40, 0x20, 0x7c},
    {0x1c, 0x20, 0x40, 0x20, 0x1c},
    {0x3c, 0x40, 0x30, 0x40, 0x3c},
    {0x44, 0x28, 0x10, 0x28, 0x44},
    {0x0c, 0x50, 0x50, 0x50, 0x3c},
    {0x44, 0x64, 0x54, 0x4c, 0x44},
    {0, 8, 0x36, 0x41, 0},
    {0, 0, 0x7f, 0, 0},
    {0, 0x41, 0x36, 8, 0},
    {8, 4, 8, 0x10, 8},
    {0, 0, 0, 0, 0},
};

static HAL_StatusTypeDef write_command(uint8_t command, const uint8_t* data,
                                       uint16_t length) {
  HAL_StatusTypeDef status;

  if (Display_IsBusy()) {
    return HAL_BUSY;
  }
  HAL_GPIO_WritePin(LCD_CS_GPIO_Port, LCD_CS_Pin, GPIO_PIN_RESET);
  HAL_GPIO_WritePin(LCD_DC_GPIO_Port, LCD_DC_Pin, GPIO_PIN_RESET);
  status = HAL_SPI_Transmit(&hspi1, &command, 1u, 20u);
  if (status == HAL_OK && data != NULL && length > 0u) {
    HAL_GPIO_WritePin(LCD_DC_GPIO_Port, LCD_DC_Pin, GPIO_PIN_SET);
    status = HAL_SPI_Transmit(&hspi1, (uint8_t*)data, length, 20u);
  }
  HAL_GPIO_WritePin(LCD_CS_GPIO_Port, LCD_CS_Pin, GPIO_PIN_SET);
  return status;
}

static void copy_text(char* destination, const char* source) {
  if (source == NULL) {
    source = "";
  }
  strncpy(destination, source, UI_TEXT_CAPACITY - 1u);
  destination[UI_TEXT_CAPACITY - 1u] = '\0';
}

static bool snapshot_changed(const Display_Model* model,
                             const Display_Battery* battery) {
  Ui_Snapshot* next = &next_snapshot;
  size_t i;

  memset(next, 0, sizeof(*next));
  copy_text(next->profile_name, model->profile_name);
  copy_text(next->button_name, model->button_name);
  copy_text(next->status_text, model->status_text);
  next->learning = model->learning;
  next->transmitting = model->transmitting;
  next->stateful = model->stateful;
  next->ac_power = model->ac_power;
  next->temperature_c = model->temperature_c;
  next->ac_mode = model->ac_mode;
  next->fan_level = model->fan_level;
  next->swing = model->swing;
  next->battery = *battery;
  next->profile_count = model->profiles == NULL ? 0u : model->profile_count;
  if (next->profile_count > DISPLAY_MAX_PROFILE_ITEMS) {
    next->profile_count = DISPLAY_MAX_PROFILE_ITEMS;
  }
  for (i = 0u; i < next->profile_count; ++i) {
    next->profiles[i].id = model->profiles[i].id;
    copy_text(next->profiles[i].label, model->profiles[i].label);
  }
  next->button_count = model->buttons == NULL ? 0u : model->button_count;
  if (next->button_count > DISPLAY_MAX_BUTTON_ITEMS) {
    next->button_count = DISPLAY_MAX_BUTTON_ITEMS;
  }
  for (i = 0u; i < next->button_count; ++i) {
    next->buttons[i].id = model->buttons[i].id;
    copy_text(next->buttons[i].label, model->buttons[i].label);
  }
  if (memcmp(&snapshot, next, sizeof(*next)) == 0) {
    return false;
  }
  snapshot = *next;
  if (current_view == DISPLAY_VIEW_HOME &&
      selected_item > snapshot.button_count) {
    selected_item = (uint8_t)snapshot.button_count;
  }
  return true;
}

static void add_rect(int16_t x, int16_t y, uint16_t width, uint16_t height,
                     Display_Color color) {
  Ui_Command* command;
  if (command_count >= UI_MAX_COMMANDS) {
    return;
  }
  command = &commands[command_count++];
  *command = (Ui_Command){.type = UI_COMMAND_RECT,
                          .x = x,
                          .y = y,
                          .width = width,
                          .height = height,
                          .foreground = color};
}

static void add_text(int16_t x, int16_t y, const char* text,
                     Display_Color color, uint8_t scale) {
  Ui_Command* command;
  if (command_count >= UI_MAX_COMMANDS || text == NULL) {
    return;
  }
  command = &commands[command_count++];
  *command = (Ui_Command){.type = UI_COMMAND_TEXT,
                          .x = x,
                          .y = y,
                          .foreground = color,
                          .text = text,
                          .scale = scale};
}

static void add_battery(int16_t x, int16_t y) {
  Ui_Command* command;
  if (command_count >= UI_MAX_COMMANDS) {
    return;
  }
  command = &commands[command_count++];
  *command = (Ui_Command){
      .type = UI_COMMAND_BATTERY,
      .x = x,
      .y = y,
      .width = 24u,
      .height = 11u,
      .value = snapshot.battery.available ? snapshot.battery.percent : 0xFFu,
      .flag = snapshot.battery.charging,
      .foreground = !snapshot.battery.available
                        ? COLOR_GREY
                        : (snapshot.battery.low ? COLOR_RED : COLOR_GREEN)};
}

static void add_header(const char* title) {
  uint8_t percent = snapshot.battery.percent;

  if (snapshot.battery.available) {
    if (percent >= 100u) {
      battery_text[0] = '1';
      battery_text[1] = '0';
      battery_text[2] = '0';
      battery_text[3] = '%';
      battery_text[4] = '\0';
    } else {
      battery_text[0] = percent >= 10u ? (char)('0' + percent / 10u) : ' ';
      battery_text[1] = (char)('0' + percent % 10u);
      battery_text[2] = '%';
      battery_text[3] = '\0';
    }
  } else {
    battery_text[0] = '-';
    battery_text[1] = '-';
    battery_text[2] = '%';
    battery_text[3] = '\0';
  }

  add_rect(0, 0, DISPLAY_WIDTH, 20, COLOR_DARK_GREY);
  add_text(6, 6, title, COLOR_WHITE, 1);
  add_text(174, 6, battery_text,
           snapshot.battery.available ? COLOR_WHITE : COLOR_GREY, 1);
  add_battery(205, 4);
}

static void build_home(void) {
  uint8_t row;
  const char* footer;

  add_header("IR REMOTE");
  if (snapshot.button_count == 0u) {
    add_text(13, 25, "NO SAVED ACTIONS", COLOR_GREY, 1);
  }
  for (row = 0u; row < 4u; ++row) {
    size_t item_index = (size_t)list_start + row;
    const char* label;
    int16_t y = (int16_t)(43 + row * 19);

    if (item_index > snapshot.button_count) {
      break;
    }
    label = item_index < snapshot.button_count
                ? snapshot.buttons[item_index].label
                : "+ RECORD NEW ACTION";
    if (selected_item == item_index) {
      add_rect(6, y - 4, 228, 17, COLOR_BLUE);
    }
    add_text(13, y, label[0] ? label : "UNNAMED ACTION", COLOR_WHITE, 1);
  }
  footer = selected_item < snapshot.button_count ? "OK: PLAY  LEFT: DELETE"
                                                 : "OK: RECORD";
  add_text(8, 123, footer, COLOR_GREY, 1);
}

static void build_profiles(void) {
  uint8_t i;
  add_header("PROFILES");
  for (i = 0; i < 4u; ++i) {
    size_t item_index = (size_t)list_start + i;
    const char* label;
    int16_t y = (int16_t)(28 + i * 23);
    if (item_index > snapshot.profile_count) {
      break;
    }
    label = item_index < snapshot.profile_count
                ? snapshot.profiles[item_index].label
                : "+ LEARN NEW";
    if (selected_item == item_index) {
      add_rect(6, y - 4, 228, 19, COLOR_BLUE);
    }
    add_text(13, y, label[0] ? label : "UNNAMED", COLOR_WHITE, 1);
  }
  add_text(8, 123, "UP/DOWN  OK: SELECT  BACK", COLOR_GREY, 1);
}

static void build_learn(void) {
  add_header("RECORD NEW ACTION");
  add_text(24, 37, "POINT REMOTE HERE", COLOR_WHITE, 1);
  add_rect(20, 70, 200, 26, COLOR_YELLOW);
  add_text(70, 79, snapshot.learning ? "LISTENING..." : "PREPARING...",
           COLOR_BLACK, 1);
  add_text(60, 114, "BACK: CANCEL", COLOR_GREY, 1);
}

static void build_operation(const char* title, Display_Color color) {
  add_header(title);
  add_rect(12, 42, 216, 46, color);
  add_text(20, 61,
           snapshot.status_text[0] ? snapshot.status_text : "WORKING...",
           color == COLOR_YELLOW ? COLOR_BLACK : COLOR_WHITE, 1);
  add_text(65, 114, "BACK: CANCEL", COLOR_GREY, 1);
}

static void build_result(void) {
  add_header("RESULT");
  add_rect(12, 42, 216, 46, COLOR_GREEN);
  add_text(20, 61, snapshot.status_text[0] ? snapshot.status_text : "COMPLETE",
           COLOR_BLACK, 1);
  add_text(47, 114, "OK/BACK: HOME", COLOR_GREY, 1);
}

static void build_delete_confirm(void) {
  const char* name =
      snapshot.button_name[0] ? snapshot.button_name : "UNNAMED ACTION";

  add_header("DELETE ACTION");
  add_text(42, 34, "DELETE SAVED ACTION?", COLOR_WHITE, 1);
  add_rect(12, 51, 216, 32, COLOR_RED);
  add_text(20, 63, name, COLOR_WHITE, 1);
  add_text(73, 96, "OK: DELETE", COLOR_RED, 1);
  add_text(61, 116, "BACK: CANCEL", COLOR_GREY, 1);
}

static void build_assign(void) {
  uint8_t i;
  add_header("ASSIGN BUTTON");
  if (snapshot.button_count == 0u) {
    add_text(34, 55, "NO BUTTONS AVAILABLE", COLOR_GREY, 1);
  }
  for (i = 0; i < 4u; ++i) {
    size_t item_index = (size_t)list_start + i;
    int16_t y = (int16_t)(30 + i * 22);
    if (item_index >= snapshot.button_count) {
      break;
    }
    if (selected_item == item_index) {
      add_rect(6, y - 4, 228, 19, COLOR_BLUE);
    }
    add_text(13, y,
             snapshot.buttons[item_index].label[0]
                 ? snapshot.buttons[item_index].label
                 : "UNNAMED",
             COLOR_WHITE, 1);
  }
  add_text(8, 123, "UP/DOWN  OK: ASSIGN  BACK", COLOR_GREY, 1);
}

static void build_ac_state(void) {
  static const char* const modes[] = {"AUTO", "COOL", "DRY", "FAN", "HEAT"};
  static char temperature[8];
  static char fan[8];
  uint8_t mode = snapshot.ac_mode < 5u ? snapshot.ac_mode : 0u;
  int temperature_value = snapshot.temperature_c;
  if (temperature_value < 0) {
    temperature_value = 0;
  }
  temperature[0] = (char)('0' + (temperature_value / 10) % 10);
  temperature[1] = (char)('0' + temperature_value % 10);
  temperature[2] = 'C';
  temperature[3] = '\0';
  fan[0] = 'F';
  fan[1] = 'A';
  fan[2] = 'N';
  fan[3] = ' ';
  fan[4] = (char)('0' + (snapshot.fan_level % 10u));
  fan[5] = '\0';
  add_header("AIR CONDITIONER");
  add_text(3, (int16_t)(33 + selected_item * 16), ">", COLOR_YELLOW, 1);
  add_text(12, 34, snapshot.ac_power ? "POWER ON" : "POWER OFF",
           snapshot.ac_power ? COLOR_GREEN : COLOR_GREY, 1);
  add_text(12, 51, modes[mode], COLOR_WHITE, 1);
  add_text(12, 67, temperature, COLOR_CYAN, 1);
  add_text(12, 83, fan, COLOR_WHITE, 1);
  add_text(12, 99, snapshot.swing ? "SWING ON" : "SWING OFF", COLOR_WHITE, 1);
  add_text(12, 120, "ARROWS: EDIT  OK: SEND", COLOR_GREY, 1);
}

static void build_error(void) {
  add_rect(0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT, COLOR_NAVY);
  add_header("ERROR");
  add_rect(0, 24, DISPLAY_WIDTH, 18, COLOR_RED);
  add_text(12, 30,
           snapshot.status_text[0] ? snapshot.status_text : "UNKNOWN ERROR",
           COLOR_WHITE, 1);
  add_text(56, 112, "BACK TO CONTINUE", COLOR_GREY, 1);
}

static void build_test_pattern(void) {
  add_rect(0, 0, 40, DISPLAY_HEIGHT, COLOR_WHITE);
  add_rect(40, 0, 40, DISPLAY_HEIGHT, COLOR_YELLOW);
  add_rect(80, 0, 40, DISPLAY_HEIGHT, COLOR_CYAN);
  add_rect(120, 0, 40, DISPLAY_HEIGHT, COLOR_GREEN);
  add_rect(160, 0, 40, DISPLAY_HEIGHT, COLOR_RED);
  add_rect(200, 0, 40, DISPLAY_HEIGHT, COLOR_BLUE);
  add_rect(0, 0, DISPLAY_WIDTH, 2, COLOR_WHITE);
  add_rect(0, 133, DISPLAY_WIDTH, 2, COLOR_WHITE);
  add_rect(0, 0, 2, DISPLAY_HEIGHT, COLOR_WHITE);
  add_rect(238, 0, 2, DISPLAY_HEIGHT, COLOR_WHITE);
}

static void build_commands(void) {
  command_count = 0u;
  add_rect(0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT, COLOR_NAVY);
  if (test_pattern) {
    build_test_pattern();
    return;
  }
  switch (current_view) {
    case DISPLAY_VIEW_HOME:
      build_home();
      break;
    case DISPLAY_VIEW_LEARN:
      build_learn();
      break;
    case DISPLAY_VIEW_SAVING:
      build_operation("SAVING", COLOR_YELLOW);
      break;
    case DISPLAY_VIEW_TRANSMIT:
      build_operation("TRANSMITTING", COLOR_BLUE);
      break;
    case DISPLAY_VIEW_RESULT:
      build_result();
      break;
    case DISPLAY_VIEW_DELETE_CONFIRM:
      build_delete_confirm();
      break;
    case DISPLAY_VIEW_PROFILES:
      build_profiles();
      break;
    case DISPLAY_VIEW_ASSIGN_BUTTON:
      build_assign();
      break;
    case DISPLAY_VIEW_AC_STATE:
      build_ac_state();
      break;
    case DISPLAY_VIEW_ERROR:
    default:
      build_error();
      break;
  }
}

static bool glyph_pixel(char character, uint8_t x, uint8_t y) {
  uint8_t index;
  if (character < 32 || character > 127 || x >= 5u || y >= 7u) {
    return false;
  }
  index = (uint8_t)character - 32u;
  return ((font_5x7[index][x] >> y) & 1u) != 0u;
}

static bool command_pixel(const Ui_Command* command, uint16_t x, uint16_t y,
                          Display_Color* color) {
  int32_t local_x = (int32_t)x - command->x;
  int32_t local_y = (int32_t)y - command->y;
  if (command->type == UI_COMMAND_RECT) {
    if (local_x >= 0 && local_y >= 0 && local_x < command->width &&
        local_y < command->height) {
      *color = command->foreground;
      return true;
    }
  } else if (command->type == UI_COMMAND_TEXT) {
    uint8_t scale = command->scale == 0u ? 1u : command->scale;
    uint16_t character_width = (uint16_t)(6u * scale);
    size_t text_length;
    size_t index;
    uint8_t glyph_x;
    uint8_t glyph_y;
    if (local_x < 0 || local_y < 0 || local_y >= (int32_t)(7u * scale)) {
      return false;
    }
    index = (size_t)local_x / character_width;
    text_length = strlen(command->text);
    if (index >= text_length) {
      return false;
    }
    glyph_x = (uint8_t)(((uint16_t)local_x % character_width) / scale);
    glyph_y = (uint8_t)((uint16_t)local_y / scale);
    if (glyph_pixel(command->text[index], glyph_x, glyph_y)) {
      *color = command->foreground;
      return true;
    }
  } else if (command->type == UI_COMMAND_BATTERY) {
    if (local_x < 0 || local_y < 0 || local_x >= 27 || local_y >= 11) {
      return false;
    }
    if ((local_x < 24 &&
         (local_x == 0 || local_x == 23 || local_y == 0 || local_y == 10)) ||
        (local_x >= 24 && local_x <= 26 && local_y >= 3 && local_y <= 7)) {
      *color = COLOR_WHITE;
      return true;
    }
    if (command->value != 0xFFu && local_x >= 2 && local_x <= 21 &&
        local_y >= 2 && local_y <= 8 &&
        (uint16_t)(local_x - 1) * 5u <= command->value) {
      *color = command->foreground;
      return true;
    }
    if (command->flag && local_y >= 2 && local_y <= 8 &&
        ((local_y <= 4 && local_x == 12) || (local_y >= 4 && local_x == 11) ||
         (local_y >= 4 && local_x == 12))) {
      *color = COLOR_YELLOW;
      return true;
    }
  }
  return false;
}

static Display_Color render_pixel(uint16_t x, uint16_t y) {
  Display_Color color = COLOR_BLACK;
  size_t i;
  for (i = 0; i < command_count; ++i) {
    Display_Color candidate;
    if (command_pixel(&commands[i], x, y, &candidate)) {
      color = candidate;
    }
  }
  return color;
}

HAL_StatusTypeDef Display_Init(void) {
  HAL_StatusTypeDef status;
  uint8_t pixel_format = 0x55u;

  HAL_GPIO_WritePin(LCD_CS_GPIO_Port, LCD_CS_Pin, GPIO_PIN_SET);
  HAL_GPIO_WritePin(LCD_DC_GPIO_Port, LCD_DC_Pin, GPIO_PIN_SET);
  HAL_GPIO_WritePin(LCD_RESET_GPIO_Port, LCD_RESET_Pin, GPIO_PIN_RESET);
  HAL_Delay(20u);
  HAL_GPIO_WritePin(LCD_RESET_GPIO_Port, LCD_RESET_Pin, GPIO_PIN_SET);
  HAL_Delay(120u);
  status = write_command(DISPLAY_CMD_SWRESET, NULL, 0u);
  HAL_Delay(150u);
  if (status == HAL_OK) {
    status = write_command(DISPLAY_CMD_SLPOUT, NULL, 0u);
  }
  HAL_Delay(120u);
  if (status == HAL_OK) {
    status = write_command(DISPLAY_ST7789_COLMOD, &pixel_format, 1u);
  }
  if (status == HAL_OK) {
    status = Display_SetRotation(current_rotation);
  }
  if (status == HAL_OK) {
    status = write_command(DISPLAY_CMD_INVON, NULL, 0u);
  }
  if (status == HAL_OK) {
    status = write_command(DISPLAY_CMD_NORON, NULL, 0u);
  }
  HAL_Delay(10u);
  if (status == HAL_OK) {
    status = write_command(DISPLAY_CMD_DISPON, NULL, 0u);
  }
  HAL_Delay(20u);
  initialized = status == HAL_OK;
  sleeping = false;
  Display_Invalidate();
  return status;
}

HAL_StatusTypeDef Display_SetRotation(Display_Rotation rotation) {
  uint8_t madctl;
  switch (rotation) {
    case DISPLAY_ROTATION_0:
      madctl = DISPLAY_MADCTL_MX | DISPLAY_MADCTL_MY | DISPLAY_MADCTL_BGR;
      break;
    case DISPLAY_ROTATION_90:
      madctl = DISPLAY_MADCTL_MY | DISPLAY_MADCTL_MV | DISPLAY_MADCTL_BGR;
      break;
    case DISPLAY_ROTATION_180:
      madctl = DISPLAY_MADCTL_BGR;
      break;
    case DISPLAY_ROTATION_270:
      madctl = DISPLAY_MADCTL_MX | DISPLAY_MADCTL_MV | DISPLAY_MADCTL_BGR;
      break;
    default:
      return HAL_ERROR;
  }
  current_rotation = rotation;
  Display_Invalidate();
  return write_command(DISPLAY_ST7789_MADCTL, &madctl, 1u);
}

HAL_StatusTypeDef Display_SetBacklight(bool enabled) {
  /* The finalized schematic ties BLK directly to 3.3 V. */
  (void)enabled;
  return HAL_OK;
}

HAL_StatusTypeDef Display_PrepareSleep(void) {
  HAL_StatusTypeDef status;

  if (!initialized) {
    return HAL_ERROR;
  }
  if (sleeping) {
    return HAL_OK;
  }
  if (Display_IsBusy()) {
    return HAL_BUSY;
  }

  status = write_command(DISPLAY_CMD_DISPOFF, NULL, 0u);
  if (status == HAL_OK) {
    HAL_Delay(20u);
    status = write_command(DISPLAY_CMD_SLPIN, NULL, 0u);
  }
  if (status == HAL_OK) {
    HAL_Delay(120u);
    sleeping = true;
    rendering = false;
  } else {
    (void)write_command(DISPLAY_CMD_DISPON, NULL, 0u);
  }
  return status;
}

HAL_StatusTypeDef Display_HandleWake(void) {
  HAL_StatusTypeDef status;

  if (!initialized) {
    return HAL_ERROR;
  }
  if (!sleeping) {
    return HAL_OK;
  }

  status = write_command(DISPLAY_CMD_SLPOUT, NULL, 0u);
  if (status == HAL_OK) {
    HAL_Delay(120u);
    status = write_command(DISPLAY_CMD_DISPON, NULL, 0u);
  }
  if (status == HAL_OK) {
    HAL_Delay(20u);
    sleeping = false;
    Display_Invalidate();
  }
  return status;
}

bool Display_IsSleeping(void) { return sleeping; }

bool Display_IsBusy(void) {
  if (dma_active && HAL_SPI_GetState(&hspi1) == HAL_SPI_STATE_READY) {
    HAL_GPIO_WritePin(LCD_CS_GPIO_Port, LCD_CS_Pin, GPIO_PIN_SET);
    dma_active = false;
  }
  return dma_active || HAL_SPI_GetState(&hspi1) != HAL_SPI_STATE_READY;
}

HAL_StatusTypeDef Display_WriteWindow(const Display_Rect* rect,
                                      const Display_Color* pixels,
                                      size_t pixel_count) {
  uint8_t coordinates[4];
  uint16_t x_end;
  uint16_t y_end;
  size_t i;
  HAL_StatusTypeDef status;
  if (rect == NULL || pixels == NULL || rect->width == 0u ||
      rect->height == 0u || rect->x >= DISPLAY_WIDTH ||
      rect->y >= DISPLAY_HEIGHT || rect->width > DISPLAY_WIDTH - rect->x ||
      rect->height > DISPLAY_HEIGHT - rect->y ||
      pixel_count != (size_t)rect->width * rect->height ||
      pixel_count > DISPLAY_DMA_MAX_PIXELS) {
    return HAL_ERROR;
  }
  if (Display_IsBusy()) {
    return HAL_BUSY;
  }
  for (i = 0; i < pixel_count; ++i) {
    dma_bytes[i * 2u] = (uint8_t)(pixels[i] >> 8);
    dma_bytes[i * 2u + 1u] = (uint8_t)pixels[i];
  }
  x_end = (uint16_t)(rect->x + rect->width - 1u + DISPLAY_X_OFFSET);
  y_end = (uint16_t)(rect->y + rect->height - 1u + DISPLAY_Y_OFFSET);
  coordinates[0] = (uint8_t)((rect->x + DISPLAY_X_OFFSET) >> 8);
  coordinates[1] = (uint8_t)(rect->x + DISPLAY_X_OFFSET);
  coordinates[2] = (uint8_t)(x_end >> 8);
  coordinates[3] = (uint8_t)x_end;
  status = write_command(DISPLAY_ST7789_CASET, coordinates, 4u);
  coordinates[0] = (uint8_t)((rect->y + DISPLAY_Y_OFFSET) >> 8);
  coordinates[1] = (uint8_t)(rect->y + DISPLAY_Y_OFFSET);
  coordinates[2] = (uint8_t)(y_end >> 8);
  coordinates[3] = (uint8_t)y_end;
  if (status == HAL_OK) {
    status = write_command(DISPLAY_ST7789_RASET, coordinates, 4u);
  }
  if (status == HAL_OK) {
    status = write_command(DISPLAY_ST7789_RAMWR, NULL, 0u);
  }
  if (status != HAL_OK) {
    return status;
  }
  HAL_GPIO_WritePin(LCD_CS_GPIO_Port, LCD_CS_Pin, GPIO_PIN_RESET);
  HAL_GPIO_WritePin(LCD_DC_GPIO_Port, LCD_DC_Pin, GPIO_PIN_SET);
  dma_active = true;
  status =
      HAL_SPI_Transmit_DMA(&hspi1, dma_bytes, (uint16_t)(pixel_count * 2u));
  if (status != HAL_OK) {
    dma_active = false;
    HAL_GPIO_WritePin(LCD_CS_GPIO_Port, LCD_CS_Pin, GPIO_PIN_SET);
  }
  return status;
}

void Display_SetView(Display_View view) {
  if (view <= DISPLAY_VIEW_ERROR && current_view != view) {
    current_view = view;
    selected_item = 0u;
    list_start = 0u;
    Display_Invalidate();
  }
}

Display_View Display_GetView(void) { return current_view; }

static void emit_action(Display_ActionType type, uint32_t item_id,
                        Display_AcField field, int16_t value) {
  if (pending_action.type == DISPLAY_ACTION_NONE) {
    pending_action = (Display_Action){
        .type = type, .item_id = item_id, .ac_field = field, .value = value};
  }
}

static void move_list_selection(bool down, size_t maximum) {
  if (down) {
    if (selected_item < maximum) {
      ++selected_item;
    }
  } else if (selected_item > 0u) {
    --selected_item;
  }
  if (selected_item < list_start) {
    list_start = selected_item;
  } else if (selected_item >= (uint8_t)(list_start + 4u)) {
    list_start = (uint8_t)(selected_item - 3u);
  }
  Display_Invalidate();
}

void Display_HandleInput(Display_Input input) {
  switch (current_view) {
    case DISPLAY_VIEW_HOME:
      if (input == DISPLAY_INPUT_UP) {
        move_list_selection(false, snapshot.button_count);
      } else if (input == DISPLAY_INPUT_DOWN) {
        move_list_selection(true, snapshot.button_count);
      } else if (input == DISPLAY_INPUT_SELECT) {
        if (selected_item < snapshot.button_count) {
          emit_action(DISPLAY_ACTION_TRANSMIT,
                      snapshot.buttons[selected_item].id,
                      DISPLAY_AC_FIELD_POWER, 0);
        } else {
          emit_action(DISPLAY_ACTION_START_LEARN, 0u, DISPLAY_AC_FIELD_POWER,
                      0);
        }
      } else if (input == DISPLAY_INPUT_LEFT &&
                 selected_item < snapshot.button_count) {
        emit_action(DISPLAY_ACTION_REQUEST_DELETE,
                    snapshot.buttons[selected_item].id, DISPLAY_AC_FIELD_POWER,
                    0);
      }
      break;
    case DISPLAY_VIEW_PROFILES:
      if (input == DISPLAY_INPUT_UP) {
        move_list_selection(false, snapshot.profile_count);
      } else if (input == DISPLAY_INPUT_DOWN) {
        move_list_selection(true, snapshot.profile_count);
      } else if (input == DISPLAY_INPUT_SELECT) {
        if (selected_item < snapshot.profile_count) {
          emit_action(DISPLAY_ACTION_SELECT_PROFILE,
                      snapshot.profiles[selected_item].id,
                      DISPLAY_AC_FIELD_POWER, 0);
          Display_SetView(DISPLAY_VIEW_HOME);
        } else {
          Display_SetView(DISPLAY_VIEW_LEARN);
        }
      } else if (input == DISPLAY_INPUT_BACK) {
        Display_SetView(DISPLAY_VIEW_HOME);
      }
      break;
    case DISPLAY_VIEW_LEARN:
      if (input == DISPLAY_INPUT_BACK) {
        emit_action(DISPLAY_ACTION_CANCEL, 0u, DISPLAY_AC_FIELD_POWER, 0);
        Display_SetView(DISPLAY_VIEW_HOME);
      }
      break;
    case DISPLAY_VIEW_SAVING:
    case DISPLAY_VIEW_TRANSMIT:
      if (input == DISPLAY_INPUT_BACK) {
        emit_action(DISPLAY_ACTION_CANCEL, 0u, DISPLAY_AC_FIELD_POWER, 0);
      }
      break;
    case DISPLAY_VIEW_RESULT:
      if (input == DISPLAY_INPUT_BACK || input == DISPLAY_INPUT_SELECT) {
        emit_action(DISPLAY_ACTION_CANCEL, 0u, DISPLAY_AC_FIELD_POWER, 0);
      }
      break;
    case DISPLAY_VIEW_DELETE_CONFIRM:
      if (input == DISPLAY_INPUT_SELECT) {
        emit_action(DISPLAY_ACTION_CONFIRM_DELETE, 0u, DISPLAY_AC_FIELD_POWER,
                    0);
      } else if (input == DISPLAY_INPUT_BACK) {
        emit_action(DISPLAY_ACTION_CANCEL, 0u, DISPLAY_AC_FIELD_POWER, 0);
      }
      break;
    case DISPLAY_VIEW_ASSIGN_BUTTON:
      if (input == DISPLAY_INPUT_UP) {
        move_list_selection(false, snapshot.button_count > 0u
                                       ? snapshot.button_count - 1u
                                       : 0u);
      } else if (input == DISPLAY_INPUT_DOWN) {
        move_list_selection(
            true, snapshot.button_count > 0u ? snapshot.button_count - 1u : 0u);
      } else if (input == DISPLAY_INPUT_SELECT &&
                 selected_item < snapshot.button_count) {
        emit_action(DISPLAY_ACTION_SELECT_BUTTON,
                    snapshot.buttons[selected_item].id, DISPLAY_AC_FIELD_POWER,
                    0);
        Display_SetView(DISPLAY_VIEW_HOME);
      } else if (input == DISPLAY_INPUT_BACK) {
        emit_action(DISPLAY_ACTION_CANCEL, 0u, DISPLAY_AC_FIELD_POWER, 0);
        Display_SetView(DISPLAY_VIEW_HOME);
      }
      break;
    case DISPLAY_VIEW_AC_STATE:
      if (input == DISPLAY_INPUT_UP) {
        move_list_selection(false, DISPLAY_AC_FIELD_SWING);
      } else if (input == DISPLAY_INPUT_DOWN) {
        move_list_selection(true, DISPLAY_AC_FIELD_SWING);
      } else if (input == DISPLAY_INPUT_LEFT || input == DISPLAY_INPUT_RIGHT) {
        int16_t delta = input == DISPLAY_INPUT_RIGHT ? 1 : -1;
        int16_t value = 0;
        switch ((Display_AcField)selected_item) {
          case DISPLAY_AC_FIELD_POWER:
            value = snapshot.ac_power ? 0 : 1;
            break;
          case DISPLAY_AC_FIELD_MODE:
            value = (int16_t)((snapshot.ac_mode + (delta > 0 ? 1u : 4u)) % 5u);
            break;
          case DISPLAY_AC_FIELD_TEMPERATURE:
            value = snapshot.temperature_c + delta;
            if (value < 16) {
              value = 16;
            } else if (value > 30) {
              value = 30;
            }
            break;
          case DISPLAY_AC_FIELD_FAN:
            value =
                (int16_t)((snapshot.fan_level + (delta > 0 ? 1u : 4u)) % 5u);
            break;
          case DISPLAY_AC_FIELD_SWING:
            value = snapshot.swing ? 0 : 1;
            break;
          default:
            break;
        }
        emit_action(DISPLAY_ACTION_AC_CHANGE, 0u,
                    (Display_AcField)selected_item, value);
      } else if (input == DISPLAY_INPUT_SELECT) {
        emit_action(DISPLAY_ACTION_AC_TRANSMIT, 0u, DISPLAY_AC_FIELD_POWER, 0);
      } else if (input == DISPLAY_INPUT_BACK) {
        Display_SetView(DISPLAY_VIEW_HOME);
      }
      break;
    case DISPLAY_VIEW_ERROR:
      if (input == DISPLAY_INPUT_BACK) {
        emit_action(DISPLAY_ACTION_CANCEL, 0u, DISPLAY_AC_FIELD_POWER, 0);
        Display_SetView(DISPLAY_VIEW_HOME);
      }
      break;
    default:
      Display_SetView(DISPLAY_VIEW_HOME);
      break;
  }
}

bool Display_GetAction(Display_Action* action) {
  if (action == NULL || pending_action.type == DISPLAY_ACTION_NONE) {
    return false;
  }
  *action = pending_action;
  pending_action = (Display_Action){0};
  return true;
}

void Display_Render(const Display_Model* model,
                    const Display_Battery* battery) {
  Display_Rect stripe;
  uint16_t stripe_height;
  uint16_t x;
  uint16_t y;
  size_t index = 0u;
  if (!initialized || sleeping || model == NULL || battery == NULL) {
    return;
  }
  if (snapshot_changed(model, battery)) {
    redraw_requested = true;
  }
  if (Display_IsBusy()) {
    return;
  }
  if (!rendering) {
    if (!redraw_requested) {
      return;
    }
    build_commands();
    render_y = 0u;
    rendering = true;
    redraw_requested = false;
  }
  stripe_height = DISPLAY_HEIGHT - render_y;
  if (stripe_height > UI_STRIPE_HEIGHT) {
    stripe_height = UI_STRIPE_HEIGHT;
  }
  for (y = 0u; y < stripe_height; ++y) {
    for (x = 0u; x < DISPLAY_WIDTH; ++x) {
      tile_pixels[index++] = render_pixel(x, (uint16_t)(render_y + y));
    }
  }
  stripe = (Display_Rect){
      .x = 0u, .y = render_y, .width = DISPLAY_WIDTH, .height = stripe_height};
  if (Display_WriteWindow(&stripe, tile_pixels, index) == HAL_OK) {
    render_y = (uint16_t)(render_y + stripe_height);
    if (render_y >= DISPLAY_HEIGHT) {
      rendering = false;
    }
  }
}

void Display_Invalidate(void) {
  redraw_requested = true;
  if (!dma_active) {
    rendering = false;
  }
}

void Display_SetTestPattern(bool enabled) {
  if (test_pattern != enabled) {
    test_pattern = enabled;
    Display_Invalidate();
  }
}
