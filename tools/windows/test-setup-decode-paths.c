/* Standalone check for the native waypoint decoder. */
#include "../../src/native/sl_setup_decode_paths.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "waypoint decode check failed at line %d: %s\n", \
                __LINE__, #expr); \
        return 1; \
    } \
} while (0)

static void put32(unsigned char *p, unsigned int value)
{
    p[0] = (unsigned char) (value >> 24);
    p[1] = (unsigned char) (value >> 16);
    p[2] = (unsigned char) (value >> 8);
    p[3] = (unsigned char) value;
}

int main(void)
{
    unsigned char data[192];
    SlSetupWireHeader header;
    SlSetupHostWaypoint waypoints[2];
    SlSetupHostWaygroup groups[2];
    SlSetupHostPath paths[2];
    signed int ids[3];
    signed int group_ids[3];
    signed int path_ids[2];
    size_t count = 0;
    size_t id_words = 0;

    memset(data, 0, sizeof(data));
    put32(data, 40);             /* waypoint section */
    put32(data + 4, 88);         /* waygroup section */
    put32(data + 16, 144);       /* patrol-path section */
    put32(data + 40, 5);         /* pad */
    put32(data + 44, 72);        /* neighbours offset */
    put32(data + 48, 2);         /* group */
    put32(data + 56, 0xffffffffu); /* terminal waypoint */
    put32(data + 72, 1);
    put32(data + 76, 2);
    put32(data + 80, 0xffffffffu);
    put32(data + 88, 124);       /* group neighbours */
    put32(data + 92, 132);       /* group waypoints */
    put32(data + 96, 7);         /* group distance */
    put32(data + 124, 0xffffffffu);
    put32(data + 132, 4);
    put32(data + 136, 0xffffffffu);
    put32(data + 144, 168);      /* path waypoint IDs */
    data[148] = 3;               /* path ID */
    data[149] = 5;               /* loop flag */
    data[150] = 0;
    data[151] = 2;               /* file len */
    put32(data + 168, 9);
    put32(data + 172, 0xffffffffu);

    CHECK(sl_setup_wire_header(data, sizeof(data), &header) == 0);
    CHECK(sl_setup_waypoints_measure(data, sizeof(data), &header,
                                     &count, &id_words) == 0);
    CHECK(count == 2 && id_words == 3);
    CHECK(sl_setup_waypoints_decode(data, sizeof(data), &header,
                                    waypoints, 2, ids, 3) == 0);
    CHECK(waypoints[0].pad_id == 5 && waypoints[0].group_num == 2);
    CHECK(waypoints[0].neighbours == ids && ids[0] == 1 &&
          ids[1] == 2 && ids[2] == -1);
    CHECK(waypoints[1].pad_id == -1 && waypoints[1].neighbours == 0);
    CHECK(sl_setup_waypoints_decode(data, sizeof(data), &header,
                                    waypoints, 1, ids, 3) == -1);

    CHECK(sl_setup_waygroups_measure(data, sizeof(data), &header,
                                     &count, &id_words) == 0);
    CHECK(count == 2 && id_words == 3);
    CHECK(sl_setup_waygroups_decode(data, sizeof(data), &header,
                                    groups, 2, group_ids, 3) == 0);
    CHECK(groups[0].dist == 7 && groups[0].neighbours == group_ids &&
          group_ids[0] == -1 && groups[0].waypoints == group_ids + 1 &&
          group_ids[1] == 4 && group_ids[2] == -1);
    CHECK(groups[1].neighbours == 0 && groups[1].waypoints == 0);
    CHECK(sl_setup_waygroups_decode(data, sizeof(data), &header,
                                    groups, 2, group_ids, 2) == -1);

    CHECK(sl_setup_paths_measure(data, sizeof(data), &header,
                                 &count, &id_words) == 0);
    CHECK(count == 2 && id_words == 2);
    CHECK(sl_setup_paths_decode(data, sizeof(data), &header,
                                paths, 2, path_ids, 2) == 0);
    CHECK(paths[0].id == 3 && paths[0].is_loop == 5 && paths[0].len == 2);
    CHECK(paths[0].waypoints == path_ids && path_ids[0] == 9 &&
          path_ids[1] == -1 && paths[1].waypoints == 0);
    CHECK(sl_setup_paths_decode(data, sizeof(data), &header,
                                paths, 1, path_ids, 2) == -1);

    put32(data + 44, 4);         /* points inside the file header */
    CHECK(sl_setup_waypoints_measure(data, sizeof(data), &header,
                                     &count, &id_words) == -1);
    put32(data + 44, 72);
    memset(data + 80, 0, sizeof(data) - 80); /* no terminated neighbour list */
    CHECK(sl_setup_waypoints_measure(data, sizeof(data), &header,
                                     &count, &id_words) == -1);

    puts("setup waypoint decode: OK");
    return 0;
}
