#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "../../src/native/sl_setup_prop_sequence.h"

int main(void)
{
    union { void *align; unsigned char bytes[64]; } native_records[3] = {{0}};
    SlSetupWireHeader header;
    SlSetupPropWireRef refs[3];
    SlSetupPropSequence sequence;
    size_t count;

    /* Header word 3 points to a seven-word guard, followed by one-word
     * default record and a terminal word. */
    /* Set guard at 40 and terminator at 72. */
    {
        unsigned char full[76] = {0};
        full[15] = 40;
        full[43] = 9;
        full[71] = 0;
        full[75] = SL_SETUP_WIRE_END_TYPE;
        assert(sl_setup_wire_header(full, sizeof(full), &header) == 0);
        assert(sl_setup_prop_wire_refs(full, sizeof(full), &header,
                                       0, 0, &count) == 0);
        assert(count == 3);
        assert(sl_setup_prop_wire_refs(full, sizeof(full), &header,
                                       refs, 3, &count) == 0);
        assert(refs[0].offset == 40 && refs[0].type == 9 && refs[0].words == 7);
        assert(refs[1].offset == 68 && refs[1].type == 0 && refs[1].words == 1);
        assert(refs[2].offset == 72 && refs[2].type == 0x30 && refs[2].words == 1);
        assert(sl_setup_prop_wire_refs(full, sizeof(full), &header,
                                       refs, 2, &count) == -1);
        full[75] = 0;
        assert(sl_setup_prop_wire_refs(full, sizeof(full), &header,
                                       0, 0, &count) == -1);
    }

    assert(sl_setup_prop_sequence_bind(&sequence, native_records,
                                        sizeof(native_records[0]), 3) == 0);
    assert(sl_setup_prop_sequence_at(&sequence, 0) == native_records[0].bytes);
    assert(sl_setup_prop_sequence_next(&sequence, native_records[0].bytes) ==
           native_records[1].bytes);
    assert(sl_setup_prop_sequence_next(&sequence, native_records[1].bytes) ==
           native_records[2].bytes);
    assert(sl_setup_prop_sequence_next(&sequence, native_records[2].bytes) == 0);
    assert(sl_setup_prop_sequence_index(&sequence, native_records[1].bytes) == 1);
    assert(sl_setup_prop_sequence_index(&sequence, native_records[0].bytes + 1) == 3);
    assert(sl_setup_prop_sequence_at(&sequence, 3) == 0);
    assert(sl_setup_prop_sequence_bind(&sequence, native_records, 0, 3) == -1);

    {
        unsigned char full[216] = {0};
        SlSetupPropWireRef known_refs[4];
        union { void *align; unsigned char bytes[512]; } known_records[4] = {{0}};
        full[15] = 40;
        full[43] = 9;   /* guard */
        full[71] = 3;   /* ordinary object */
        full[199] = 22; /* tag */
        full[215] = SL_SETUP_WIRE_END_TYPE;
        assert(sl_setup_wire_header(full, sizeof(full), &header) == 0);
        assert(sl_setup_prop_wire_refs(full, sizeof(full), &header,
                                       known_refs, 4, &count) == 0);
        assert(count == 4);
        assert(sl_setup_prop_sequence_bind(&sequence, known_records,
                                           sizeof(known_records[0]), count) == 0);
        assert(sl_setup_prop_sequence_decode_known(full, sizeof(full),
                                                    known_refs, count,
                                                    &sequence) == 0);
        assert(known_records[0].bytes[3] == 9);
        assert(known_records[1].bytes[3] == 3);
        assert(known_records[2].bytes[3] == 22);
        assert(known_records[3].bytes[3] == SL_SETUP_WIRE_END_TYPE);
        assert(sl_setup_prop_sequence_next(&sequence, known_records[2].bytes) ==
               known_records[3].bytes);
        known_refs[1].type = 0;
        known_records[0].bytes[0] = 0x5a;
        assert(sl_setup_prop_sequence_decode_known(full, sizeof(full),
                                                    known_refs, count,
                                                    &sequence) == -2);
        assert(known_records[0].bytes[0] == 0x5a);
        known_refs[1].type = 3;
        full[215] = 0;
        assert(sl_setup_prop_sequence_decode_known(full, sizeof(full),
                                                    known_refs, count,
                                                    &sequence) == -1);
    }
    {
        unsigned char full[444] = {0};
        SlSetupPropWireRef known_refs[4];
        union { void *align; unsigned char bytes[512]; } known_records[4] = {{0}};
        full[15] = 40;
        full[43] = 4;    /* key, 33 words */
        full[175] = 7;   /* ammo crate, 33 words */
        full[307] = 21;  /* armour, 34 words */
        full[443] = SL_SETUP_WIRE_END_TYPE;
        assert(sl_setup_wire_header(full, sizeof(full), &header) == 0);
        assert(sl_setup_prop_wire_refs(full, sizeof(full), &header,
                                       known_refs, 4, &count) == 0);
        assert(count == 4);
        assert(sl_setup_prop_sequence_bind(&sequence, known_records,
                                           sizeof(known_records[0]), count) == 0);
        assert(sl_setup_prop_sequence_decode_known(full, sizeof(full),
                                                    known_refs, count,
                                                    &sequence) == 0);
        assert(known_records[0].bytes[3] == 4);
        assert(known_records[1].bytes[3] == 7);
        assert(known_records[2].bytes[3] == 21);
        assert(known_records[3].bytes[3] == SL_SETUP_WIRE_END_TYPE);
    }
    puts("setup prop sequence: OK");
    return 0;
}
