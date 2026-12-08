#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../src/native/sl_gfx_wire.h"

int main(void)
{
    const uint8_t packets[] = {
        0x04, 0xf0, 0x01, 0x00, 0x06, 0x00, 0x01, 0x20,
        0xb8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    uintptr_t output[4] = { 0, 0, 0, 0 };
    uintptr_t short_output[3] = { 11, 12, 13 };

    if (!sl_gfx_wire_expand(packets, sizeof(packets), output, 2) ||
        output[0] != 0x04f00100u || output[1] != 0x06000120u ||
        output[2] != 0xb8000000u || output[3] != 0) {
        fputs("Gfx wire expansion failed\n", stderr);
        return 1;
    }
    if (sl_gfx_wire_expand(packets, sizeof(packets), short_output, 1) ||
        short_output[0] != 11 || short_output[1] != 12 ||
        short_output[2] != 13 ||
        sl_gfx_wire_expand(packets, sizeof(packets) - 1, output, 2) ||
        sl_gfx_wire_expand(NULL, sizeof(packets), output, 2)) {
        fputs("Gfx wire bounds failed\n", stderr);
        return 1;
    }
    puts("Gfx wire 8-byte to host-word conversion: pass");
    return 0;
}
