/**
 * @file storage_profiles.h
 * @brief Save remotes, buttons, raw IR waveforms, and stateful AC data.
 */
#ifndef STORAGE_PROFILES_H
#define STORAGE_PROFILES_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ir_subsystem.h"

#define STORAGE_PROFILE_NAME_LEN 32u
#define STORAGE_BUTTON_NAME_LEN 24u
#define STORAGE_MAX_BUTTONS 32u
#define STORAGE_FLASH_PAGE_BYTES 1024u

/** @brief ID for one saved remote profile. */
typedef uint32_t Storage_ProfileId;

/** @brief ID for one button inside a profile. */
typedef uint32_t Storage_ButtonId;

/** @brief Result of a storage operation. */
typedef enum {
  STORAGE_OK,
  STORAGE_NOT_FOUND,
  STORAGE_FULL,
  STORAGE_CRC_ERROR,
  STORAGE_BAD_VERSION,
  STORAGE_BAD_ARGUMENT,
  STORAGE_FLASH_ERROR,
} Storage_Status;

/** @brief What kind of profile is saved. */
typedef enum {
  STORAGE_PROFILE_RAW,
  STORAGE_PROFILE_STATEFUL_AC,
} Storage_ProfileType;

/** @brief What kind of data a button stores. */
typedef enum {
  STORAGE_BUTTON_RAW_WAVEFORM,
  STORAGE_BUTTON_AC_STATE,
} Storage_ButtonType;

/** @brief Small profile summary for menus. */
typedef struct {
  Storage_ProfileId id;
  char name[STORAGE_PROFILE_NAME_LEN];
  Storage_ProfileType type;
  Ir_Protocol protocol;
  uint16_t button_count;
} Storage_Profile;

/** @brief Small button summary for menus. Large payloads are loaded separately. */
typedef struct {
  Storage_ButtonId id;
  char name[STORAGE_BUTTON_NAME_LEN];
  Storage_ButtonType type;
} Storage_Button;

/** @brief Storage health information. */
typedef struct {
  uint32_t used_bytes;
  uint32_t free_bytes;
  uint32_t crc_errors;
} Storage_Info;

/** @brief Initialize and scan saved records. */
Storage_Status Storage_Init(void);

/** @brief Erase all saved profiles. */
Storage_Status Storage_Format(void);

/** @brief Get storage usage and error counters. */
Storage_Status Storage_GetInfo(Storage_Info* info);

/** @brief Create one saved remote profile. */
Storage_Status Storage_CreateProfile(const char* name, Storage_ProfileType type,
                                     Ir_Protocol protocol,
                                     Storage_ProfileId* profile_id);

/** @brief Delete one profile and its buttons. */
Storage_Status Storage_DeleteProfile(Storage_ProfileId profile_id);

/** @brief List saved profiles for the UI. */
Storage_Status Storage_ListProfiles(Storage_Profile* profiles, size_t capacity,
                                    size_t* count);

/** @brief Save or update one button summary.
 *
 * Set button->id to zero to create a new button. Storage assigns a globally
 * increasing ID and writes it back to button->id. A nonzero ID updates an
 * existing button in the selected profile.
 */
Storage_Status Storage_SaveButton(Storage_ProfileId profile_id,
                                  Storage_Button* button);

/** @brief List button summaries for one profile. */
Storage_Status Storage_ListButtons(Storage_ProfileId profile_id,
                                   Storage_Button* buttons, size_t capacity,
                                   size_t* count);

/** @brief Delete one button and its payload. */
Storage_Status Storage_DeleteButton(Storage_ProfileId profile_id,
                                    Storage_ButtonId button_id);

/** @brief Save a raw learned IR waveform payload. */
Storage_Status Storage_SaveWaveform(Storage_ProfileId profile_id,
                                    Storage_ButtonId button_id,
                                    const Ir_Waveform* waveform);

/** @brief Load a raw learned IR waveform payload. */
Storage_Status Storage_LoadWaveform(Storage_ProfileId profile_id,
                                    Storage_ButtonId button_id,
                                    Ir_Waveform* waveform);

/** @brief Save the current AC state maintained by a stateful profile. */
Storage_Status Storage_SaveAcState(Storage_ProfileId profile_id,
                                   const Ir_AcState* state);

/** @brief Load the current AC state maintained by a stateful profile. */
Storage_Status Storage_LoadAcState(Storage_ProfileId profile_id,
                                   Ir_AcState* state);

/** @brief CRC32 helper for records and test files. */
uint32_t Storage_Crc32(const void* data, size_t length, uint32_t seed);

/** @brief Export one profile to a text test format. */
Storage_Status Storage_ExportProfile(Storage_ProfileId profile_id, char* buffer,
                                     size_t capacity, size_t* written);

/** @brief Import one profile from a text test format. */
Storage_Status Storage_ImportProfile(const char* data, size_t length,
                                     Storage_ProfileId* profile_id);

#ifdef __cplusplus
}
#endif

#endif /* STORAGE_PROFILES_H */
