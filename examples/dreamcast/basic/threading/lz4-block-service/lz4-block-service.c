/* KallistiOS ##version##

   lz4-block-service.c
   Copyright (C) 2026 Joseph Black
*/

#include <kos.h>
#include <kos/lz4_block_service.h>
#include <lz4.h>
#include <errno.h>
#include <stdalign.h>
#include <stdio.h>
#include <string.h>

static alignas(32) uint8_t stacks[2][8192];
static uint8_t plain[4096], packed[LZ4_COMPRESSBOUND(sizeof(plain))];
static lz4_block_job_t encode, decode;

/* Runs on the decoder fiber. The output is borrowed until this returns. */
static int compare(void *output, size_t bytes, void *scratch,
                   size_t scratch_bytes, void *expected) {
    (void)scratch;
    (void)scratch_bytes;
    return memcmp(output, expected, bytes) ? EILSEQ : 0;
}

/* A game can poll once per update instead. Never block the service thread. */
static int run(lz4_block_service_t *service, lz4_block_job_t *job, size_t *bytes) {
    uint64_t deadline = timer_ms_gettime64() + 2000;
    int result;

    if(lz4_block_submit(service, job) < 0)
        return -1;
    while(!(result = lz4_block_poll(job, bytes))) {
        if(timer_ms_gettime64() >= deadline)
            return -1; /* Static job and buffers survive through shutdown. */
        thd_pass();
    }
    return result;
}

int main(void) {
    fiber_service_executor_t *executor = fiber_service_executor_create();
    if(!executor)
        return 1;

    lz4_block_service_t *encoder = lz4_block_service_add(executor,
        stacks[0], sizeof(stacks[0]), LZ4_BLOCK_ENCODE, 1, sizeof(plain), 0);
    lz4_block_service_t *decoder = lz4_block_service_add(executor,
        stacks[1], sizeof(stacks[1]), LZ4_BLOCK_DECODE, 1, sizeof(plain), sizeof(plain));
    int failed = 1;

    if(!encoder || !decoder || fiber_service_executor_start(executor, NULL) < 0)
        goto done;

    encode.source = plain;
    encode.source_bytes = sizeof(plain);
    encode.destination = packed;
    encode.destination_bytes = sizeof(packed);
    decode.source = packed;
    decode.destination_bytes = sizeof(plain);
    decode.consume = compare;
    decode.data = plain;

    for(unsigned i = 0; i < 32; ++i) {
        memset(plain, (int)i, sizeof(plain));
        if(run(encoder, &encode, &decode.source_bytes) < 0 ||
           run(decoder, &decode, NULL) < 0)
            goto done;
    }
    failed = 0;

done:
    if(fiber_service_executor_destroy(executor) < 0)
        return 1;
    if(encoder && lz4_block_service_destroy(encoder) < 0)
        failed = 1;
    if(decoder && lz4_block_service_destroy(decoder) < 0)
        failed = 1;
    puts(failed ? "LZ4 service failed" : "32 LZ4 service round trips passed");
    return failed;
}
