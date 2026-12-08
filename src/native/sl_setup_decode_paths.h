#ifndef SL_SETUP_DECODE_PATHS_H
#define SL_SETUP_DECODE_PATHS_H

#include "sl_setup_wire.h"

/* Host-owned counterpart of setup section 0's 16-byte PathPreset record.
 * On Win64, the neighbour pointer must not be read from the file record. */
typedef struct SlSetupHostWaypoint {
    signed int pad_id;
    signed int *neighbours;
    signed int group_num;
    signed int dist;
} SlSetupHostWaypoint;

typedef struct SlSetupHostWaygroup {
    signed int *neighbours;
    signed int *waypoints;
    signed int dist;
} SlSetupHostWaygroup;

typedef struct SlSetupHostPath {
    signed int *waypoints;
    unsigned char id;
    unsigned char is_loop;
    unsigned short len;
} SlSetupHostPath;

/* Counts include the terminal waypoint (pad_id == -1) and every terminal
 * neighbour ID (-1). The caller supplies storage in the decode step. */
int sl_setup_waypoints_measure(const unsigned char *data, size_t bytes,
                               const SlSetupWireHeader *header,
                               size_t *waypoints, size_t *id_words);

/* Translate section 0 into host records and host-endian ID arrays. The output
 * owns no file pointers and remains valid only while caller storage lives. */
int sl_setup_waypoints_decode(const unsigned char *data, size_t bytes,
                              const SlSetupWireHeader *header,
                              SlSetupHostWaypoint *waypoints,
                              size_t waypoint_capacity,
                              signed int *ids, size_t id_capacity);

/* Section 1: 12-byte waygroup records, terminated by a zero neighbour offset.
 * Both ID lists on each non-terminal record end with -1. */
int sl_setup_waygroups_measure(const unsigned char *data, size_t bytes,
                               const SlSetupWireHeader *header,
                               size_t *waygroups, size_t *id_words);
int sl_setup_waygroups_decode(const unsigned char *data, size_t bytes,
                              const SlSetupWireHeader *header,
                              SlSetupHostWaygroup *waygroups,
                              size_t waygroup_capacity,
                              signed int *ids, size_t id_capacity);

/* Section 4: 8-byte patrol-path records, terminated by a zero list offset.
 * Byte 4 is the path ID, byte 5 is the loop flag, and bytes 6-7 are len. */
int sl_setup_paths_measure(const unsigned char *data, size_t bytes,
                           const SlSetupWireHeader *header,
                           size_t *paths, size_t *id_words);
int sl_setup_paths_decode(const unsigned char *data, size_t bytes,
                          const SlSetupWireHeader *header,
                          SlSetupHostPath *paths, size_t path_capacity,
                          signed int *ids, size_t id_capacity);

#endif
