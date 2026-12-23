#include "rusty_office.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int send_json(RoHandle *doc, uint32_t op, const char *json) {
    return ro_call_v1(doc, op, (const uint8_t *)json, strlen(json));
}

int main(void) {
    size_t n;
    RoHandle *doc = ro_create_v1();
    assert(send_json(doc, RO_REQUEST, "{\"op\":\"info\"}") == 1);
    assert(send_json(doc, RO_FILE, "{\"op\":\"new_word\"}") == 0);
    assert(send_json(doc, RO_REQUEST,
        "{\"op\":\"word\",\"edits\":[{\"op\":\"paragraph\",\"text\":\"Test\"}]}") == 0);
    assert(send_json(doc, RO_REQUEST, "{\"op\":\"compatibility\"}") == 0);
    assert(send_json(doc, RO_REQUEST, "{\"op\":\"review_changes\"}") == 0);
    assert(send_json(doc, RO_REQUEST, "{\"op\":\"undo\",\"revision\":0}") == 2);
    assert(send_json(doc, RO_EXPORT, "{\"format\":\"original\"}") == 0);
    const uint8_t *result = ro_output_v1(doc, &n);
    assert(n > 4 && !memcmp(result, "PK", 2));
    uint8_t *copy = malloc(n);
    assert(copy);
    memcpy(copy, result, n);
    assert(ro_call_v1(doc, RO_OPEN_BYTES, copy, n) == 0);
    free(copy);
    assert(send_json(doc, RO_EXPORT, "{\"format\":\"txt\"}") == 0);
    result = ro_output_v1(doc, &n);
    assert(n >= 4 && !memcmp(result, "Test", 4));
    ro_destroy_v1(doc);
    puts("C ABI OK");
}
