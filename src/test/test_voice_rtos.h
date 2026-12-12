#ifndef TEST_VOICE_RTOS_H
#define TEST_VOICE_RTOS_H

/* Full-duplex 10ms/20ms FreeRTOS voice task integration test (AMR + alg_3a).
 * Returns 0 on pass, non-zero on failure. No-op (returns 0) when FREERTOS_ENABLE=0. */
int test_voice_rtos_run(void);

#endif /* TEST_VOICE_RTOS_H */
