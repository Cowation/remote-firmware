/**
 * @file app.h
 * @brief Top-level IR remote application state machine.
 */
#ifndef APP_H
#define APP_H

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Initialize storage, telemetry, UI state, and diagnostics. */
void App_Init(void);

/** @brief Run one non-blocking application iteration. */
void App_RunOnce(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_H */
