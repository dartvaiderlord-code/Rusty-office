#ifndef RUSTY_OFFICE_H
#define RUSTY_OFFICE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct RoHandle RoHandle;
enum RoOperation { RO_OPEN_BYTES = 1, RO_REQUEST = 2, RO_EXPORT = 3, RO_FILE = 4 };
/* One handle per document, all calls on its creating thread, no re-entry. */
RoHandle *ro_create_v1(void);
/* Input is a separate, readable buffer. Pass UTF-8 JSON except for OPEN_BYTES.
   0 success, 1 error, 2 revision conflict, 3 engine panic, -1 invalid pointer.
   Use only trusted host requests with RO_FILE, which can read and write files. */
int32_t ro_call_v1(RoHandle *, uint32_t operation, const uint8_t *input, size_t length);
/* Borrowed buffer, not NUL terminated. Copy before the next call or destroy.
   On failure (1..3) contains a UTF-8 error. Never free it or pass it as input. */
const uint8_t *ro_output_v1(const RoHandle *, size_t *length);
void ro_destroy_v1(RoHandle *);
#ifdef __cplusplus
}
#endif
#endif
