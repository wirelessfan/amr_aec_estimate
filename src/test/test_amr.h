#ifndef TEST_AMR_H
#define TEST_AMR_H

/*
 * Run AMR-NB (8 kHz) and AMR-WB (16 kHz) encode + decode loopback self-tests.
 * Returns 0 on pass, non-zero on failure.
 */
int test_amr_run(void);

#endif /* TEST_AMR_H */
