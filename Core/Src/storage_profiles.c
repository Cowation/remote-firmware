#include "storage_profiles.h"

#include <string.h>

#include "platform_integration.h"

extern const uint8_t __storage_start__[];
extern const uint8_t __storage_end__[];

#define STORAGE_FLASH_DATABASE_START ((uint32_t)(uintptr_t)__storage_start__)
#define STORAGE_FLASH_DATABASE_END ((uint32_t)(uintptr_t)__storage_end__)
#define STORAGE_FLASH_DATABASE_BYTES \
  (STORAGE_FLASH_DATABASE_END - STORAGE_FLASH_DATABASE_START)
#define STORAGE_FLASH_DATABASE_EXPECTED_BYTES (16u * 1024u)

#define STORAGE_RECORD_HEADER_BYTES 8u
#define STORAGE_RECORD_ALIGNMENT 2u
#define STORAGE_RECORD_MARKER_ERASED 0xFFu
#define STORAGE_RECORD_MARKER_VALID 0xAAu
#define STORAGE_RECORD_MARKER_OBSOLETE 0x00u
#define STORAGE_RECORD_FORMAT_VERSION 2u
#define STORAGE_RECORD_KIND_MASK 0x0Fu
#define STORAGE_RECORD_VERSION_SHIFT 4u

#define STORAGE_MAX_PROFILES 4u
#define STORAGE_MAX_INDEXED_BUTTONS 16u

#define STORAGE_PROFILE_BODY_BYTES 46u
#define STORAGE_BUTTON_BODY_BYTES 36u
#define STORAGE_WAVEFORM_FIXED_BODY_BYTES 16u
#define STORAGE_AC_STATE_BODY_BYTES 16u
#define STORAGE_BUTTON_DELETE_BODY_BYTES 8u
#define STORAGE_MAX_RECORD_BYTES                                     \
  (STORAGE_RECORD_HEADER_BYTES + STORAGE_WAVEFORM_FIXED_BODY_BYTES + \
   (IR_MAX_EDGES * 4u))

/*
 * Record header, stored little-endian:
 *   byte 0: commit marker
 *   byte 1: format version in the high nibble, record kind in the low nibble
 *   bytes 2..3: total record length, including this header
 *   bytes 4..7: CRC32 over bytes 1..3 followed by the serialized record body
 *   byte 8: serialized record body
 *
 * Records are halfword-aligned so marker and type can be committed together by
 * the final Flash halfword write.
 */
typedef enum {
  STORAGE_RECORD_PROFILE = 1u,
  STORAGE_RECORD_BUTTON = 2u,
  STORAGE_RECORD_WAVEFORM = 3u,
  STORAGE_RECORD_AC_STATE = 4u,
  STORAGE_RECORD_BUTTON_DELETE = 5u,
} Storage_RecordKind;

typedef struct {
  Storage_ProfileId id;
  uint32_t record_address;
  uint32_t ac_state_record_address;
} Storage_ProfileIndex;

typedef struct {
  Storage_ButtonId id;
  Storage_ProfileId profile_id;
  uint32_t button_record_address;
  uint32_t payload_record_address;
} Storage_ButtonIndex;

static Storage_ProfileIndex profile_index[STORAGE_MAX_PROFILES];
static Storage_ButtonIndex button_index[STORAGE_MAX_INDEXED_BUTTONS];
static uint8_t record_buffer[STORAGE_MAX_RECORD_BYTES];
static size_t profile_index_count;
static size_t button_index_count;
static Storage_Info storage_info;
static uint32_t storage_write_address = STORAGE_FLASH_DATABASE_START;
static Storage_ProfileId next_profile_id = 1u;
static Storage_ButtonId next_button_id = 1u;
static bool storage_initialized;
static const uint8_t* storage_database = __storage_start__;

static uint16_t Storage_ReadU16(const uint8_t* data) {
  return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static uint32_t Storage_ReadU32(const uint8_t* data) {
  return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
         ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static void Storage_WriteU16(uint8_t* data, uint16_t value) {
  data[0] = (uint8_t)value;
  data[1] = (uint8_t)(value >> 8);
}

static void Storage_WriteU32(uint8_t* data, uint32_t value) {
  data[0] = (uint8_t)value;
  data[1] = (uint8_t)(value >> 8);
  data[2] = (uint8_t)(value >> 16);
  data[3] = (uint8_t)(value >> 24);
}

static size_t Storage_AlignUp(size_t value, size_t alignment) {
  return (value + alignment - 1u) & ~(alignment - 1u);
}

static bool Storage_IsErased(const uint8_t* data, size_t length) {
  size_t index;

  for (index = 0u; index < length; ++index) {
    if (data[index] != STORAGE_RECORD_MARKER_ERASED) {
      return false;
    }
  }

  return true;
}

static bool Storage_HasNullTerminator(const uint8_t* data, size_t length) {
  size_t index;

  for (index = 0u; index < length; ++index) {
    if (data[index] == '\0') {
      return true;
    }
  }

  return false;
}

static bool Storage_StringIsValid(const char* text, size_t capacity) {
  if (text == NULL) {
    return false;
  }

  return Storage_HasNullTerminator((const uint8_t*)text, capacity);
}

static void Storage_CopyFixedString(uint8_t* destination, const char* source,
                                    size_t capacity) {
  size_t index = 0u;

  memset(destination, 0, capacity);
  while (index + 1u < capacity && source[index] != '\0') {
    destination[index] = (uint8_t)source[index];
    ++index;
  }
}

static const uint8_t* Storage_AddressToPointer(uint32_t address) {
  if (address < STORAGE_FLASH_DATABASE_START ||
      address >= STORAGE_FLASH_DATABASE_END) {
    return NULL;
  }

  return storage_database + (address - STORAGE_FLASH_DATABASE_START);
}

static size_t Storage_FindProgrammedBytes(const uint8_t* database) {
  size_t offset = STORAGE_FLASH_DATABASE_BYTES;

  while (offset > 0u && database[offset - 1u] == STORAGE_RECORD_MARKER_ERASED) {
    --offset;
  }

  return Storage_AlignUp(offset, STORAGE_RECORD_ALIGNMENT);
}

static uint8_t Storage_EncodeRecordType(Storage_RecordKind kind) {
  return (
      uint8_t)((STORAGE_RECORD_FORMAT_VERSION << STORAGE_RECORD_VERSION_SHIFT) |
               (uint8_t)kind);
}

static bool Storage_DecodeRecordType(uint8_t encoded_type,
                                     Storage_RecordKind* kind) {
  uint8_t version = encoded_type >> STORAGE_RECORD_VERSION_SHIFT;
  uint8_t raw_kind = encoded_type & STORAGE_RECORD_KIND_MASK;

  if (version != STORAGE_RECORD_FORMAT_VERSION ||
      raw_kind < STORAGE_RECORD_PROFILE ||
      raw_kind > STORAGE_RECORD_BUTTON_DELETE) {
    return false;
  }

  *kind = (Storage_RecordKind)raw_kind;
  return true;
}

static bool Storage_RecordLengthIsValid(Storage_RecordKind kind,
                                        const uint8_t* body,
                                        uint16_t total_length) {
  uint16_t edge_count;
  size_t expected_length;

  switch (kind) {
    case STORAGE_RECORD_PROFILE:
      return total_length ==
             STORAGE_RECORD_HEADER_BYTES + STORAGE_PROFILE_BODY_BYTES;

    case STORAGE_RECORD_BUTTON:
      return total_length ==
             STORAGE_RECORD_HEADER_BYTES + STORAGE_BUTTON_BODY_BYTES;

    case STORAGE_RECORD_WAVEFORM:
      if (total_length <
          STORAGE_RECORD_HEADER_BYTES + STORAGE_WAVEFORM_FIXED_BODY_BYTES) {
        return false;
      }

      edge_count = Storage_ReadU16(body + 12u);
      if (edge_count > IR_MAX_EDGES) {
        return false;
      }

      expected_length = STORAGE_RECORD_HEADER_BYTES +
                        STORAGE_WAVEFORM_FIXED_BODY_BYTES +
                        ((size_t)edge_count * 4u);
      return total_length == expected_length;

    case STORAGE_RECORD_AC_STATE:
      return total_length ==
             STORAGE_RECORD_HEADER_BYTES + STORAGE_AC_STATE_BODY_BYTES;

    case STORAGE_RECORD_BUTTON_DELETE:
      return total_length ==
             STORAGE_RECORD_HEADER_BYTES + STORAGE_BUTTON_DELETE_BODY_BYTES;

    default:
      return false;
  }
}

static bool Storage_RecordBodyIsValid(Storage_RecordKind kind,
                                      const uint8_t* body) {
  uint16_t edge_count;
  size_t edge_index;

  switch (kind) {
    case STORAGE_RECORD_PROFILE:
      return Storage_ReadU32(body) != 0u &&
             Storage_HasNullTerminator(body + 4u, STORAGE_PROFILE_NAME_LEN) &&
             Storage_ReadU32(body + 36u) <= STORAGE_PROFILE_STATEFUL_AC &&
             Storage_ReadU32(body + 40u) <= IR_PROTOCOL_STATEFUL_AC &&
             Storage_ReadU16(body + 44u) <= STORAGE_MAX_BUTTONS;

    case STORAGE_RECORD_BUTTON:
      return Storage_ReadU32(body) != 0u &&
             Storage_HasNullTerminator(body + 4u, STORAGE_BUTTON_NAME_LEN) &&
             Storage_ReadU32(body + 28u) <= STORAGE_BUTTON_AC_STATE &&
             Storage_ReadU32(body + 32u) != 0u;

    case STORAGE_RECORD_WAVEFORM:
      edge_count = Storage_ReadU16(body + 12u);
      if (Storage_ReadU32(body) == 0u || Storage_ReadU32(body + 4u) == 0u ||
          Storage_ReadU32(body + 8u) < IR_CARRIER_MIN_HZ ||
          Storage_ReadU32(body + 8u) > IR_CARRIER_MAX_HZ || edge_count == 0u ||
          body[14] > IR_PROTOCOL_STATEFUL_AC || body[15] > IR_SPACE) {
        return false;
      }

      for (edge_index = 0u; edge_index < edge_count; ++edge_index) {
        const uint8_t* duration =
            body + STORAGE_WAVEFORM_FIXED_BODY_BYTES + (edge_index * 4u);

        if (Storage_ReadU32(duration) == 0u ||
            Storage_ReadU32(duration) > IR_EDGE_DURATION_MAX_US) {
          return false;
        }
      }

      return true;

    case STORAGE_RECORD_AC_STATE:
      return Storage_ReadU32(body) != 0u && body[4] <= 1u &&
             Storage_ReadU32(body + 5u) <= IR_AC_FAN &&
             Storage_ReadU32(body + 9u) <= IR_FAN_HIGH && body[13] <= 1u;

    case STORAGE_RECORD_BUTTON_DELETE:
      return Storage_ReadU32(body) != 0u && Storage_ReadU32(body + 4u) != 0u;

    default:
      return false;
  }
}

uint32_t Storage_Crc32(const void* data, size_t length, uint32_t seed) {
  const uint8_t* bytes = (const uint8_t*)data;
  uint32_t crc = ~seed;
  size_t byte_index;
  uint32_t bit_index;

  for (byte_index = 0u; byte_index < length; ++byte_index) {
    crc ^= bytes[byte_index];
    for (bit_index = 0u; bit_index < 8u; ++bit_index) {
      uint32_t mask = 0u - (crc & 1u);
      crc = (crc >> 1) ^ (0xEDB88320u & mask);
    }
  }

  return ~crc;
}

static bool Storage_RecordCrcIsValid(const uint8_t* record,
                                     uint16_t total_length) {
  uint32_t expected_crc = Storage_ReadU32(record + 4u);
  uint32_t actual_crc = Storage_Crc32(record + 1u, 3u, 0u);

  actual_crc =
      Storage_Crc32(record + STORAGE_RECORD_HEADER_BYTES,
                    total_length - STORAGE_RECORD_HEADER_BYTES, actual_crc);
  return actual_crc == expected_crc;
}

static int Storage_FindProfileIndex(Storage_ProfileId id) {
  size_t index;

  for (index = 0u; index < profile_index_count; ++index) {
    if (profile_index[index].id == id) {
      return (int)index;
    }
  }

  return -1;
}

static int Storage_FindButtonIndex(Storage_ProfileId profile_id,
                                   Storage_ButtonId button_id) {
  size_t index;

  for (index = 0u; index < button_index_count; ++index) {
    if (button_index[index].profile_id == profile_id &&
        button_index[index].id == button_id) {
      return (int)index;
    }
  }

  return -1;
}

static int Storage_EnsureProfileIndex(Storage_ProfileId id) {
  int index = Storage_FindProfileIndex(id);
  Storage_ProfileIndex* entry;

  if (index >= 0) {
    return index;
  }

  if (profile_index_count >= STORAGE_MAX_PROFILES) {
    return -1;
  }

  index = (int)profile_index_count;
  entry = &profile_index[profile_index_count];
  entry->id = id;
  entry->record_address = 0u;
  entry->ac_state_record_address = 0u;
  ++profile_index_count;
  return index;
}

static bool Storage_IndexProfile(Storage_ProfileId id, uint32_t address,
                                 bool is_ac_state) {
  int index = Storage_EnsureProfileIndex(id);

  if (index < 0) {
    return false;
  }

  if (is_ac_state) {
    profile_index[index].ac_state_record_address = address;
  } else {
    profile_index[index].record_address = address;
  }

  return true;
}

static bool Storage_IndexButton(Storage_ProfileId profile_id,
                                Storage_ButtonId button_id, uint32_t address,
                                bool is_payload) {
  int index = Storage_FindButtonIndex(profile_id, button_id);
  Storage_ButtonIndex* entry;

  if (index < 0) {
    if (button_index_count >= STORAGE_MAX_INDEXED_BUTTONS) {
      return false;
    }

    index = (int)button_index_count;
    entry = &button_index[button_index_count];
    entry->id = button_id;
    entry->profile_id = profile_id;
    entry->button_record_address = 0u;
    entry->payload_record_address = 0u;
    ++button_index_count;
  } else {
    entry = &button_index[index];
  }

  if (is_payload) {
    entry->payload_record_address = address;
  } else {
    entry->button_record_address = address;
  }

  return true;
}

static void Storage_RemoveProfileIndex(size_t index) {
  --profile_index_count;
  if (index != profile_index_count) {
    profile_index[index] = profile_index[profile_index_count];
  }
}

static void Storage_RemoveButtonIndex(size_t index) {
  --button_index_count;
  if (index != button_index_count) {
    button_index[index] = button_index[button_index_count];
  }
}

static void Storage_UpdateNextIds(Storage_RecordKind kind,
                                  const uint8_t* body) {
  uint32_t id;

  if (kind == STORAGE_RECORD_PROFILE) {
    id = Storage_ReadU32(body);
    if (id >= next_profile_id) {
      next_profile_id = id == UINT32_MAX ? 0u : id + 1u;
    }
  } else if (kind == STORAGE_RECORD_BUTTON) {
    id = Storage_ReadU32(body);
    if (id >= next_button_id) {
      next_button_id = id == UINT32_MAX ? 0u : id + 1u;
    }
  }
}

static Storage_Status Storage_ProcessRecord(Storage_RecordKind kind,
                                            const uint8_t* body,
                                            uint32_t record_address) {
  Storage_ProfileId profile_id;
  Storage_ButtonId button_id;

  Storage_UpdateNextIds(kind, body);

  switch (kind) {
    case STORAGE_RECORD_PROFILE:
      profile_id = Storage_ReadU32(body);
      if (!Storage_IndexProfile(profile_id, record_address, false)) {
        return STORAGE_FULL;
      }
      break;

    case STORAGE_RECORD_BUTTON:
      button_id = Storage_ReadU32(body);
      profile_id = Storage_ReadU32(body + 32u);
      if (!Storage_IndexButton(profile_id, button_id, record_address, false)) {
        return STORAGE_FULL;
      }
      break;

    case STORAGE_RECORD_WAVEFORM:
      profile_id = Storage_ReadU32(body);
      button_id = Storage_ReadU32(body + 4u);
      if (!Storage_IndexButton(profile_id, button_id, record_address, true)) {
        return STORAGE_FULL;
      }
      break;

    case STORAGE_RECORD_AC_STATE:
      profile_id = Storage_ReadU32(body);
      if (!Storage_IndexProfile(profile_id, record_address, true)) {
        return STORAGE_FULL;
      }
      break;

    case STORAGE_RECORD_BUTTON_DELETE:
      profile_id = Storage_ReadU32(body);
      button_id = Storage_ReadU32(body + 4u);
      {
        int button_position = Storage_FindButtonIndex(profile_id, button_id);
        if (button_position >= 0) {
          Storage_RemoveButtonIndex((size_t)button_position);
        }
      }
      break;

    default:
      return STORAGE_FLASH_ERROR;
  }

  return STORAGE_OK;
}

static Storage_ProfileType Storage_GetIndexedProfileType(size_t index) {
  const uint8_t* record =
      Storage_AddressToPointer(profile_index[index].record_address);

  return (Storage_ProfileType)Storage_ReadU32(
      record + STORAGE_RECORD_HEADER_BYTES + 36u);
}

static Storage_ButtonType Storage_GetIndexedButtonType(size_t index) {
  const uint8_t* record =
      Storage_AddressToPointer(button_index[index].button_record_address);

  return (Storage_ButtonType)Storage_ReadU32(record +
                                             STORAGE_RECORD_HEADER_BYTES + 28u);
}

static void Storage_RemoveOrphanedEntries(void) {
  size_t index = 0u;

  while (index < profile_index_count) {
    if (profile_index[index].record_address == 0u) {
      Storage_RemoveProfileIndex(index);
    } else {
      if (profile_index[index].ac_state_record_address != 0u &&
          Storage_GetIndexedProfileType(index) != STORAGE_PROFILE_STATEFUL_AC) {
        profile_index[index].ac_state_record_address = 0u;
      }
      ++index;
    }
  }

  index = 0u;
  while (index < button_index_count) {
    Storage_ButtonIndex* entry = &button_index[index];
    Storage_ButtonType button_type;

    if (entry->button_record_address == 0u ||
        Storage_FindProfileIndex(entry->profile_id) < 0) {
      Storage_RemoveButtonIndex(index);
      continue;
    }

    button_type = Storage_GetIndexedButtonType(index);
    if (entry->payload_record_address != 0u) {
      const uint8_t* payload =
          Storage_AddressToPointer(entry->payload_record_address);
      Storage_RecordKind payload_kind;

      if (!Storage_DecodeRecordType(payload[1], &payload_kind) ||
          button_type != STORAGE_BUTTON_RAW_WAVEFORM ||
          payload_kind != STORAGE_RECORD_WAVEFORM) {
        entry->payload_record_address = 0u;
      }
    }
    /*
     * A reset, power loss, or corrupt waveform can leave a raw button summary
     * without its required payload. Do not expose that incomplete action.
     */
    if (button_type == STORAGE_BUTTON_RAW_WAVEFORM &&
        entry->payload_record_address == 0u) {
      Storage_RemoveButtonIndex(index);
      continue;
    }

    ++index;
  }
}

static Storage_Status Storage_ScanDatabase(const uint8_t* database,
                                           uint32_t database_address) {
  Storage_Status scan_status = STORAGE_OK;
  size_t physical_programmed_bytes = Storage_FindProgrammedBytes(database);
  size_t logical_used_bytes = physical_programmed_bytes;
  size_t offset = 0u;

  while (offset < physical_programmed_bytes &&
         offset + STORAGE_RECORD_HEADER_BYTES <= STORAGE_FLASH_DATABASE_BYTES) {
    const uint8_t* record = database + offset;
    uint8_t marker = record[0];
    uint16_t total_length;
    Storage_RecordKind kind;
    Storage_Status record_status;

    if (Storage_IsErased(record, STORAGE_RECORD_HEADER_BYTES)) {
      size_t next_page = Storage_AlignUp(offset + 1u, STORAGE_FLASH_PAGE_BYTES);
      if (next_page > offset) {
        offset = next_page;
      } else {
        offset += STORAGE_RECORD_ALIGNMENT;
      }
      continue;
    }

    total_length = Storage_ReadU16(record + 2u);
    if (total_length < STORAGE_RECORD_HEADER_BYTES ||
        (total_length % STORAGE_RECORD_ALIGNMENT) != 0u ||
        total_length > STORAGE_FLASH_DATABASE_BYTES - offset) {
      ++storage_info.crc_errors;
      if (scan_status != STORAGE_BAD_VERSION) {
        scan_status = STORAGE_CRC_ERROR;
      }
      offset += STORAGE_RECORD_ALIGNMENT;
      continue;
    }

    if (marker == STORAGE_RECORD_MARKER_ERASED) {
      offset += total_length;
      if (offset > logical_used_bytes) {
        logical_used_bytes = offset;
      }
      continue;
    }

    if (marker != STORAGE_RECORD_MARKER_VALID &&
        marker != STORAGE_RECORD_MARKER_OBSOLETE) {
      ++storage_info.crc_errors;
      if (scan_status != STORAGE_BAD_VERSION) {
        scan_status = STORAGE_CRC_ERROR;
      }
      offset += total_length;
      continue;
    }

    if (!Storage_DecodeRecordType(record[1], &kind)) {
      if ((record[1] >> STORAGE_RECORD_VERSION_SHIFT) !=
          STORAGE_RECORD_FORMAT_VERSION) {
        scan_status = STORAGE_BAD_VERSION;
      } else {
        ++storage_info.crc_errors;
        if (scan_status != STORAGE_BAD_VERSION) {
          scan_status = STORAGE_CRC_ERROR;
        }
      }
      offset += total_length;
      continue;
    }

    if (!Storage_RecordLengthIsValid(kind, record + STORAGE_RECORD_HEADER_BYTES,
                                     total_length) ||
        !Storage_RecordCrcIsValid(record, total_length) ||
        !Storage_RecordBodyIsValid(kind,
                                   record + STORAGE_RECORD_HEADER_BYTES)) {
      ++storage_info.crc_errors;
      if (scan_status != STORAGE_BAD_VERSION) {
        scan_status = STORAGE_CRC_ERROR;
      }
      offset += total_length;
      continue;
    }

    if (marker == STORAGE_RECORD_MARKER_OBSOLETE) {
      Storage_UpdateNextIds(kind, record + STORAGE_RECORD_HEADER_BYTES);
      offset += total_length;
      continue;
    }

    record_status =
        Storage_ProcessRecord(kind, record + STORAGE_RECORD_HEADER_BYTES,
                              database_address + (uint32_t)offset);
    if (record_status != STORAGE_OK) {
      return record_status;
    }

    offset += total_length;
  }

  Storage_RemoveOrphanedEntries();
  logical_used_bytes =
      Storage_AlignUp(logical_used_bytes, STORAGE_RECORD_ALIGNMENT);
  storage_info.used_bytes = (uint32_t)logical_used_bytes;
  storage_info.free_bytes =
      (uint32_t)(STORAGE_FLASH_DATABASE_BYTES - logical_used_bytes);
  storage_write_address = database_address + (uint32_t)logical_used_bytes;
  return scan_status;
}

static void Storage_ResetRuntimeState(void) {
  profile_index_count = 0u;
  button_index_count = 0u;
  storage_info.used_bytes = 0u;
  storage_info.free_bytes = STORAGE_FLASH_DATABASE_BYTES;
  storage_info.crc_errors = 0u;
  storage_write_address = STORAGE_FLASH_DATABASE_START;
  next_profile_id = 1u;
  next_button_id = 1u;
  storage_initialized = false;
}

static void Storage_RefreshUsage(void) {
  size_t programmed_bytes = Storage_FindProgrammedBytes(storage_database);

  storage_info.used_bytes = (uint32_t)programmed_bytes;
  storage_info.free_bytes =
      (uint32_t)(STORAGE_FLASH_DATABASE_BYTES - programmed_bytes);
  storage_write_address =
      STORAGE_FLASH_DATABASE_START + (uint32_t)programmed_bytes;
}

static Storage_Status Storage_AppendPreparedRecord(Storage_RecordKind kind,
                                                   size_t body_length,
                                                   uint32_t* record_address) {
  uint16_t total_length = (uint16_t)(STORAGE_RECORD_HEADER_BYTES + body_length);
  uint8_t encoded_type = Storage_EncodeRecordType(kind);
  const uint8_t* destination;
  uint32_t crc;
  size_t offset;
  HAL_StatusTypeDef hal_status;

  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }
  if (body_length + STORAGE_RECORD_HEADER_BYTES > STORAGE_MAX_RECORD_BYTES ||
      (total_length % STORAGE_RECORD_ALIGNMENT) != 0u) {
    return STORAGE_BAD_ARGUMENT;
  }
  if (total_length > storage_info.free_bytes ||
      storage_write_address + total_length > STORAGE_FLASH_DATABASE_END) {
    return STORAGE_FULL;
  }

  destination = Storage_AddressToPointer(storage_write_address);
  if (destination == NULL || !Storage_IsErased(destination, total_length)) {
    Storage_RefreshUsage();
    return STORAGE_FLASH_ERROR;
  }

  record_buffer[0] = STORAGE_RECORD_MARKER_VALID;
  record_buffer[1] = encoded_type;
  Storage_WriteU16(record_buffer + 2u, total_length);
  crc = Storage_Crc32(record_buffer + 1u, 3u, 0u);
  crc = Storage_Crc32(record_buffer + STORAGE_RECORD_HEADER_BYTES, body_length,
                      crc);
  Storage_WriteU32(record_buffer + 4u, crc);

  if (Platform_FlashUnlock() != HAL_OK) {
    return STORAGE_FLASH_ERROR;
  }

  hal_status = Platform_FlashProgramHalfWord(
      storage_write_address + 2u, Storage_ReadU16(record_buffer + 2u));

  for (offset = STORAGE_RECORD_HEADER_BYTES;
       hal_status == HAL_OK && offset < total_length; offset += 2u) {
    hal_status =
        Platform_FlashProgramHalfWord(storage_write_address + (uint32_t)offset,
                                      Storage_ReadU16(record_buffer + offset));
  }

  if (hal_status == HAL_OK) {
    hal_status = Platform_FlashProgramHalfWord(
        storage_write_address + 4u, Storage_ReadU16(record_buffer + 4u));
  }
  if (hal_status == HAL_OK) {
    hal_status = Platform_FlashProgramHalfWord(
        storage_write_address + 6u, Storage_ReadU16(record_buffer + 6u));
  }
  if (hal_status == HAL_OK) {
    hal_status = Platform_FlashProgramHalfWord(storage_write_address,
                                               Storage_ReadU16(record_buffer));
  }

  Platform_FlashLock();

  if (hal_status != HAL_OK) {
    uint32_t reserved_end = storage_write_address + total_length;

    storage_write_address = reserved_end;
    storage_info.used_bytes =
        storage_write_address - STORAGE_FLASH_DATABASE_START;
    storage_info.free_bytes =
        STORAGE_FLASH_DATABASE_BYTES - storage_info.used_bytes;
    return STORAGE_FLASH_ERROR;
  }

  if (record_address != NULL) {
    *record_address = storage_write_address;
  }
  storage_write_address += total_length;
  storage_info.used_bytes += total_length;
  storage_info.free_bytes -= total_length;
  return STORAGE_OK;
}

static Storage_Status Storage_MarkObsolete(uint32_t record_address) {
  const uint8_t* record = Storage_AddressToPointer(record_address);
  uint16_t marker_and_type;
  HAL_StatusTypeDef hal_status;

  if (record == NULL || record[0] != STORAGE_RECORD_MARKER_VALID) {
    return STORAGE_NOT_FOUND;
  }

  marker_and_type =
      (uint16_t)STORAGE_RECORD_MARKER_OBSOLETE | ((uint16_t)record[1] << 8);

  if (Platform_FlashUnlock() != HAL_OK) {
    return STORAGE_FLASH_ERROR;
  }
  hal_status = Platform_FlashProgramHalfWord(record_address, marker_and_type);
  Platform_FlashLock();

  return hal_status == HAL_OK ? STORAGE_OK : STORAGE_FLASH_ERROR;
}

static Storage_Status Storage_GetRecord(uint32_t record_address,
                                        Storage_RecordKind expected_kind,
                                        const uint8_t** body,
                                        uint16_t* total_length) {
  const uint8_t* record = Storage_AddressToPointer(record_address);
  Storage_RecordKind kind;
  uint16_t length;

  if (record == NULL || record[0] != STORAGE_RECORD_MARKER_VALID) {
    return STORAGE_NOT_FOUND;
  }
  if (!Storage_DecodeRecordType(record[1], &kind)) {
    return STORAGE_BAD_VERSION;
  }
  if (kind != expected_kind) {
    return STORAGE_NOT_FOUND;
  }

  length = Storage_ReadU16(record + 2u);
  if (record_address + length > STORAGE_FLASH_DATABASE_END ||
      !Storage_RecordLengthIsValid(kind, record + STORAGE_RECORD_HEADER_BYTES,
                                   length) ||
      !Storage_RecordCrcIsValid(record, length) ||
      !Storage_RecordBodyIsValid(kind, record + STORAGE_RECORD_HEADER_BYTES)) {
    return STORAGE_CRC_ERROR;
  }

  *body = record + STORAGE_RECORD_HEADER_BYTES;
  if (total_length != NULL) {
    *total_length = length;
  }
  return STORAGE_OK;
}

static Storage_Status Storage_ReadProfile(size_t index,
                                          Storage_Profile* profile) {
  const uint8_t* body;
  Storage_Status status = Storage_GetRecord(
      profile_index[index].record_address, STORAGE_RECORD_PROFILE, &body, NULL);

  if (status != STORAGE_OK) {
    return status;
  }

  profile->id = Storage_ReadU32(body);
  memcpy(profile->name, body + 4u, STORAGE_PROFILE_NAME_LEN);
  profile->name[STORAGE_PROFILE_NAME_LEN - 1u] = '\0';
  profile->type = (Storage_ProfileType)Storage_ReadU32(body + 36u);
  profile->protocol = (Ir_Protocol)Storage_ReadU32(body + 40u);
  profile->button_count = 0u;
  return STORAGE_OK;
}

static Storage_Status Storage_ReadButton(size_t index, Storage_Button* button) {
  const uint8_t* body;
  Storage_Status status =
      Storage_GetRecord(button_index[index].button_record_address,
                        STORAGE_RECORD_BUTTON, &body, NULL);

  if (status != STORAGE_OK) {
    return status;
  }

  button->id = Storage_ReadU32(body);
  memcpy(button->name, body + 4u, STORAGE_BUTTON_NAME_LEN);
  button->name[STORAGE_BUTTON_NAME_LEN - 1u] = '\0';
  button->type = (Storage_ButtonType)Storage_ReadU32(body + 28u);
  return STORAGE_OK;
}

static uint16_t Storage_CountProfileButtons(Storage_ProfileId profile_id) {
  uint16_t count = 0u;
  size_t index;

  for (index = 0u; index < button_index_count; ++index) {
    if (button_index[index].profile_id == profile_id) {
      ++count;
    }
  }

  return count;
}

/** @brief Initialize storage state and rebuild RAM indexes from Flash. */
Storage_Status Storage_Init(void) {
  Storage_Status status;

  if (STORAGE_FLASH_DATABASE_BYTES != STORAGE_FLASH_DATABASE_EXPECTED_BYTES ||
      (STORAGE_FLASH_DATABASE_START % STORAGE_FLASH_PAGE_BYTES) != 0u ||
      (STORAGE_FLASH_DATABASE_END % STORAGE_FLASH_PAGE_BYTES) != 0u) {
    return STORAGE_FLASH_ERROR;
  }
  storage_database = __storage_start__;
  Storage_ResetRuntimeState();
  status = Storage_ScanDatabase(storage_database, STORAGE_FLASH_DATABASE_START);
  if (status == STORAGE_OK || status == STORAGE_CRC_ERROR ||
      status == STORAGE_BAD_VERSION) {
    storage_initialized = true;
  }

  return status;
}

/** @brief Erase every database page and reset all IDs and RAM indexes. */
Storage_Status Storage_Format(void) {
  uint32_t page_address;
  HAL_StatusTypeDef hal_status = HAL_OK;

  if (Platform_FlashUnlock() != HAL_OK) {
    return STORAGE_FLASH_ERROR;
  }

  for (page_address = STORAGE_FLASH_DATABASE_START;
       page_address < STORAGE_FLASH_DATABASE_END && hal_status == HAL_OK;
       page_address += STORAGE_FLASH_PAGE_BYTES) {
    hal_status = Platform_FlashErasePage(page_address);
  }

  Platform_FlashLock();
  if (hal_status != HAL_OK) {
    storage_initialized = false;
    return STORAGE_FLASH_ERROR;
  }

  Storage_ResetRuntimeState();
  storage_initialized = true;
  return STORAGE_OK;
}

/** @brief Return current append-space usage and recovered CRC error count. */
Storage_Status Storage_GetInfo(Storage_Info* info) {
  if (info == NULL) {
    return STORAGE_BAD_ARGUMENT;
  }
  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }

  *info = storage_info;
  return STORAGE_OK;
}

/** @brief Append a new profile record and return its monotonic ID. */
Storage_Status Storage_CreateProfile(const char* name, Storage_ProfileType type,
                                     Ir_Protocol protocol,
                                     Storage_ProfileId* profile_id) {
  uint8_t* body = record_buffer + STORAGE_RECORD_HEADER_BYTES;
  uint32_t address;
  Storage_ProfileId id;
  Storage_Status status;

  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }
  if (!Storage_StringIsValid(name, STORAGE_PROFILE_NAME_LEN) ||
      profile_id == NULL || type > STORAGE_PROFILE_STATEFUL_AC ||
      protocol > IR_PROTOCOL_STATEFUL_AC) {
    return STORAGE_BAD_ARGUMENT;
  }
  if (profile_index_count >= STORAGE_MAX_PROFILES || next_profile_id == 0u) {
    return STORAGE_FULL;
  }

  id = next_profile_id;
  memset(body, 0, STORAGE_PROFILE_BODY_BYTES);
  Storage_WriteU32(body, id);
  Storage_CopyFixedString(body + 4u, name, STORAGE_PROFILE_NAME_LEN);
  Storage_WriteU32(body + 36u, (uint32_t)type);
  Storage_WriteU32(body + 40u, (uint32_t)protocol);
  Storage_WriteU16(body + 44u, 0u);

  status = Storage_AppendPreparedRecord(STORAGE_RECORD_PROFILE,
                                        STORAGE_PROFILE_BODY_BYTES, &address);
  if (status != STORAGE_OK) {
    return status;
  }
  if (!Storage_IndexProfile(id, address, false)) {
    return STORAGE_FULL;
  }

  next_profile_id = id == UINT32_MAX ? 0u : id + 1u;
  *profile_id = id;
  return STORAGE_OK;
}

/** @brief Mark a profile, its buttons, payloads, and AC state obsolete. */
Storage_Status Storage_DeleteProfile(Storage_ProfileId profile_id) {
  int profile_position;
  size_t button_position = 0u;
  Storage_Status status;

  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }
  profile_position = Storage_FindProfileIndex(profile_id);
  if (profile_position < 0) {
    return STORAGE_NOT_FOUND;
  }

  while (button_position < button_index_count) {
    Storage_ButtonIndex* entry = &button_index[button_position];

    if (entry->profile_id != profile_id) {
      ++button_position;
      continue;
    }
    if (entry->payload_record_address != 0u) {
      status = Storage_MarkObsolete(entry->payload_record_address);
      if (status != STORAGE_OK) {
        return status;
      }
    }
    status = Storage_MarkObsolete(entry->button_record_address);
    if (status != STORAGE_OK) {
      return status;
    }
    Storage_RemoveButtonIndex(button_position);
  }

  if (profile_index[profile_position].ac_state_record_address != 0u) {
    status = Storage_MarkObsolete(
        profile_index[profile_position].ac_state_record_address);
    if (status != STORAGE_OK) {
      return status;
    }
  }
  status = Storage_MarkObsolete(profile_index[profile_position].record_address);
  if (status != STORAGE_OK) {
    return status;
  }

  Storage_RemoveProfileIndex((size_t)profile_position);
  return STORAGE_OK;
}

/** @brief Copy profile summaries into the caller's bounded output array. */
Storage_Status Storage_ListProfiles(Storage_Profile* profiles, size_t capacity,
                                    size_t* count) {
  size_t copied = 0u;
  size_t index;
  Storage_Status status;

  if (count == NULL || (profiles == NULL && capacity != 0u)) {
    return STORAGE_BAD_ARGUMENT;
  }
  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }

  for (index = 0u; index < profile_index_count && copied < capacity; ++index) {
    status = Storage_ReadProfile(index, &profiles[copied]);
    if (status != STORAGE_OK) {
      return status;
    }
    profiles[copied].button_count =
        Storage_CountProfileButtons(profiles[copied].id);
    ++copied;
  }

  *count = copied;
  return STORAGE_OK;
}

/** @brief Create a globally numbered button or append an updated summary. */
Storage_Status Storage_SaveButton(Storage_ProfileId profile_id,
                                  Storage_Button* button) {
  uint8_t* body = record_buffer + STORAGE_RECORD_HEADER_BYTES;
  int profile_position;
  int button_position;
  bool is_new;
  Storage_ButtonId id;
  uint32_t old_address = 0u;
  uint32_t old_payload_address = 0u;
  uint32_t new_address;
  Storage_Status status;

  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }
  if (button == NULL ||
      !Storage_StringIsValid(button->name, STORAGE_BUTTON_NAME_LEN) ||
      button->type > STORAGE_BUTTON_AC_STATE) {
    return STORAGE_BAD_ARGUMENT;
  }
  profile_position = Storage_FindProfileIndex(profile_id);
  if (profile_position < 0) {
    return STORAGE_NOT_FOUND;
  }

  is_new = button->id == 0u;
  if (is_new) {
    if (next_button_id == 0u ||
        button_index_count >= STORAGE_MAX_INDEXED_BUTTONS ||
        Storage_CountProfileButtons(profile_id) >= STORAGE_MAX_BUTTONS) {
      return STORAGE_FULL;
    }
    id = next_button_id;
  } else {
    id = button->id;
    button_position = Storage_FindButtonIndex(profile_id, id);
    if (button_position < 0) {
      return STORAGE_NOT_FOUND;
    }
    old_address = button_index[button_position].button_record_address;
    old_payload_address = button_index[button_position].payload_record_address;
  }

  memset(body, 0, STORAGE_BUTTON_BODY_BYTES);
  Storage_WriteU32(body, id);
  Storage_CopyFixedString(body + 4u, button->name, STORAGE_BUTTON_NAME_LEN);
  Storage_WriteU32(body + 28u, (uint32_t)button->type);
  Storage_WriteU32(body + 32u, profile_id);

  status = Storage_AppendPreparedRecord(
      STORAGE_RECORD_BUTTON, STORAGE_BUTTON_BODY_BYTES, &new_address);
  if (status != STORAGE_OK) {
    return status;
  }
  if (!Storage_IndexButton(profile_id, id, new_address, false)) {
    return STORAGE_FULL;
  }

  button_position = Storage_FindButtonIndex(profile_id, id);
  if (!is_new && old_address != 0u) {
    status = Storage_MarkObsolete(old_address);
    if (status != STORAGE_OK) {
      return status;
    }
  }

  if (old_payload_address != 0u &&
      button->type != STORAGE_BUTTON_RAW_WAVEFORM) {
    status = Storage_MarkObsolete(old_payload_address);
    if (status != STORAGE_OK) {
      return status;
    }
    button_index[button_position].payload_record_address = 0u;
  }

  if (is_new) {
    next_button_id = id == UINT32_MAX ? 0u : id + 1u;
    button->id = id;
  }
  return STORAGE_OK;
}

/** @brief Copy one profile's button summaries into a bounded output array. */
Storage_Status Storage_ListButtons(Storage_ProfileId profile_id,
                                   Storage_Button* buttons, size_t capacity,
                                   size_t* count) {
  size_t copied = 0u;
  size_t index;
  Storage_Status status;

  if (count == NULL || (buttons == NULL && capacity != 0u)) {
    return STORAGE_BAD_ARGUMENT;
  }
  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }
  if (Storage_FindProfileIndex(profile_id) < 0) {
    return STORAGE_NOT_FOUND;
  }

  for (index = 0u; index < button_index_count && copied < capacity; ++index) {
    if (button_index[index].profile_id != profile_id) {
      continue;
    }
    status = Storage_ReadButton(index, &buttons[copied]);
    if (status != STORAGE_OK) {
      return status;
    }
    ++copied;
  }

  *count = copied;
  return STORAGE_OK;
}

/**
 * @brief Append a tombstone for one button and remove it from the live index.
 *
 * STM32F1 Flash halfwords cannot be programmed a second time, even when the
 * new value only clears bits.  Deletion therefore uses an append-only record
 * instead of changing the commit marker in an existing record.
 */
Storage_Status Storage_DeleteButton(Storage_ProfileId profile_id,
                                    Storage_ButtonId button_id) {
  uint8_t* body = record_buffer + STORAGE_RECORD_HEADER_BYTES;
  int index;
  Storage_Status status;

  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }
  index = Storage_FindButtonIndex(profile_id, button_id);
  if (index < 0) {
    return STORAGE_NOT_FOUND;
  }

  Storage_WriteU32(body, profile_id);
  Storage_WriteU32(body + 4u, button_id);
  status = Storage_AppendPreparedRecord(STORAGE_RECORD_BUTTON_DELETE,
                                        STORAGE_BUTTON_DELETE_BODY_BYTES, NULL);
  if (status != STORAGE_OK) {
    return status;
  }

  Storage_RemoveButtonIndex((size_t)index);
  return STORAGE_OK;
}

/** @brief Append the active portion of an IR waveform as a variable record. */
Storage_Status Storage_SaveWaveform(Storage_ProfileId profile_id,
                                    Storage_ButtonId button_id,
                                    const Ir_Waveform* waveform) {
  uint8_t* body = record_buffer + STORAGE_RECORD_HEADER_BYTES;
  int button_position;
  uint32_t old_address;
  uint32_t new_address;
  size_t body_length;
  size_t edge_index;
  Storage_Status status;

  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }
  if (waveform == NULL || waveform->edge_count == 0u ||
      waveform->edge_count > IR_MAX_EDGES ||
      waveform->carrier_hz < IR_CARRIER_MIN_HZ ||
      waveform->carrier_hz > IR_CARRIER_MAX_HZ ||
      waveform->protocol > IR_PROTOCOL_STATEFUL_AC) {
    return STORAGE_BAD_ARGUMENT;
  }
  for (edge_index = 0u; edge_index < waveform->edge_count; ++edge_index) {
    if (waveform->edges[edge_index].duration_us == 0u ||
        (edge_index > 0u && waveform->edges[edge_index].type ==
                                waveform->edges[edge_index - 1u].type)) {
      return STORAGE_BAD_ARGUMENT;
    }
  }

  button_position = Storage_FindButtonIndex(profile_id, button_id);
  if (button_position < 0) {
    return STORAGE_NOT_FOUND;
  }
  if (Storage_GetIndexedButtonType((size_t)button_position) !=
      STORAGE_BUTTON_RAW_WAVEFORM) {
    return STORAGE_BAD_ARGUMENT;
  }

  body_length =
      STORAGE_WAVEFORM_FIXED_BODY_BYTES + ((size_t)waveform->edge_count * 4u);
  memset(body, 0, body_length);
  Storage_WriteU32(body, profile_id);
  Storage_WriteU32(body + 4u, button_id);
  Storage_WriteU32(body + 8u, waveform->carrier_hz);
  Storage_WriteU16(body + 12u, waveform->edge_count);
  body[14] = (uint8_t)waveform->protocol;
  body[15] = (uint8_t)waveform->edges[0].type;
  for (edge_index = 0u; edge_index < waveform->edge_count; ++edge_index) {
    uint8_t* duration =
        body + STORAGE_WAVEFORM_FIXED_BODY_BYTES + (edge_index * 4u);
    Storage_WriteU32(duration, waveform->edges[edge_index].duration_us);
  }

  old_address = button_index[button_position].payload_record_address;
  status = Storage_AppendPreparedRecord(STORAGE_RECORD_WAVEFORM, body_length,
                                        &new_address);
  if (status != STORAGE_OK) {
    return status;
  }
  button_index[button_position].payload_record_address = new_address;

  if (old_address != 0u) {
    status = Storage_MarkObsolete(old_address);
    if (status != STORAGE_OK) {
      return status;
    }
  }
  return STORAGE_OK;
}

/** @brief Validate and deserialize a saved waveform into the caller's object. */
Storage_Status Storage_LoadWaveform(Storage_ProfileId profile_id,
                                    Storage_ButtonId button_id,
                                    Ir_Waveform* waveform) {
  const uint8_t* body;
  int button_position;
  uint16_t edge_count;
  size_t edge_index;
  Storage_Status status;

  if (waveform == NULL) {
    return STORAGE_BAD_ARGUMENT;
  }
  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }

  button_position = Storage_FindButtonIndex(profile_id, button_id);
  if (button_position < 0 ||
      button_index[button_position].payload_record_address == 0u) {
    return STORAGE_NOT_FOUND;
  }
  if (Storage_GetIndexedButtonType((size_t)button_position) !=
      STORAGE_BUTTON_RAW_WAVEFORM) {
    return STORAGE_BAD_ARGUMENT;
  }

  status =
      Storage_GetRecord(button_index[button_position].payload_record_address,
                        STORAGE_RECORD_WAVEFORM, &body, NULL);
  if (status != STORAGE_OK) {
    return status;
  }

  edge_count = Storage_ReadU16(body + 12u);
  waveform->carrier_hz = Storage_ReadU32(body + 8u);
  waveform->edge_count = edge_count;
  waveform->protocol = (Ir_Protocol)body[14];
  for (edge_index = 0u; edge_index < edge_count; ++edge_index) {
    const uint8_t* duration =
        body + STORAGE_WAVEFORM_FIXED_BODY_BYTES + (edge_index * 4u);
    waveform->edges[edge_index].type =
        (Ir_EdgeType)((body[15] + edge_index) & 1u);
    waveform->edges[edge_index].duration_us = Storage_ReadU32(duration);
  }

  return STORAGE_OK;
}

/** @brief Append the single current AC state owned by a stateful profile. */
Storage_Status Storage_SaveAcState(Storage_ProfileId profile_id,
                                   const Ir_AcState* state) {
  uint8_t* body = record_buffer + STORAGE_RECORD_HEADER_BYTES;
  int profile_position;
  uint32_t old_address;
  uint32_t new_address;
  Storage_Status status;

  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }
  if (state == NULL || state->mode > IR_AC_FAN || state->fan > IR_FAN_HIGH) {
    return STORAGE_BAD_ARGUMENT;
  }

  profile_position = Storage_FindProfileIndex(profile_id);
  if (profile_position < 0) {
    return STORAGE_NOT_FOUND;
  }
  if (Storage_GetIndexedProfileType((size_t)profile_position) !=
      STORAGE_PROFILE_STATEFUL_AC) {
    return STORAGE_BAD_ARGUMENT;
  }

  memset(body, 0, STORAGE_AC_STATE_BODY_BYTES);
  Storage_WriteU32(body, profile_id);
  body[4] = state->power_on ? 1u : 0u;
  Storage_WriteU32(body + 5u, (uint32_t)state->mode);
  Storage_WriteU32(body + 9u, (uint32_t)state->fan);
  body[13] = state->swing_on ? 1u : 0u;
  body[14] = (uint8_t)state->temperature_c;

  old_address = profile_index[profile_position].ac_state_record_address;
  status = Storage_AppendPreparedRecord(
      STORAGE_RECORD_AC_STATE, STORAGE_AC_STATE_BODY_BYTES, &new_address);
  if (status != STORAGE_OK) {
    return status;
  }
  profile_index[profile_position].ac_state_record_address = new_address;

  if (old_address != 0u) {
    status = Storage_MarkObsolete(old_address);
    if (status != STORAGE_OK) {
      return status;
    }
  }
  return STORAGE_OK;
}

/** @brief Validate and deserialize the current stateful profile AC state. */
Storage_Status Storage_LoadAcState(Storage_ProfileId profile_id,
                                   Ir_AcState* state) {
  const uint8_t* body;
  int profile_position;
  Storage_Status status;

  if (state == NULL) {
    return STORAGE_BAD_ARGUMENT;
  }
  if (!storage_initialized) {
    return STORAGE_FLASH_ERROR;
  }

  profile_position = Storage_FindProfileIndex(profile_id);
  if (profile_position < 0 ||
      profile_index[profile_position].ac_state_record_address == 0u) {
    return STORAGE_NOT_FOUND;
  }
  if (Storage_GetIndexedProfileType((size_t)profile_position) !=
      STORAGE_PROFILE_STATEFUL_AC) {
    return STORAGE_BAD_ARGUMENT;
  }

  status =
      Storage_GetRecord(profile_index[profile_position].ac_state_record_address,
                        STORAGE_RECORD_AC_STATE, &body, NULL);
  if (status != STORAGE_OK) {
    return status;
  }

  state->power_on = body[4] != 0u;
  state->mode = (Ir_AcMode)Storage_ReadU32(body + 5u);
  state->fan = (Ir_AcFan)Storage_ReadU32(body + 9u);
  state->swing_on = body[13] != 0u;
  state->temperature_c = (int8_t)body[14];
  return STORAGE_OK;
}

/* Storage_ExportProfile() and Storage_ImportProfile() remain intentionally
 * undefined until their external text format and ID-conflict policy are fixed.
 */
