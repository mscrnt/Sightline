#include "sl_setup_decode_paths.h"

typedef char sl_setup_signed_int_is_word[sizeof(signed int) == 4 ? 1 : -1];

static unsigned int sl_be32(const unsigned char *p)
{
    return ((unsigned int) p[0] << 24) |
           ((unsigned int) p[1] << 16) |
           ((unsigned int) p[2] << 8) |
           (unsigned int) p[3];
}

static int sl_id_list_length(const unsigned char *data, size_t bytes,
                             unsigned int offset, size_t *words)
{
    size_t pos = offset;
    size_t count = 0;

    if (offset < SL_SETUP_WIRE_HEADER_WORDS * 4 ||
        (offset & 3) || offset > bytes - 4) {
        return -1;
    }
    while (pos <= bytes - 4) {
        unsigned int id = sl_be32(data + pos);
        pos += 4;
        count++;
        if (id == 0xffffffffu) {
            *words = count;
            return 0;
        }
    }
    return -1;
}

static int sl_copy_ids(const unsigned char *data, size_t bytes,
                       unsigned int offset, signed int *ids, size_t capacity,
                       size_t *next)
{
    size_t length;
    size_t i;

    if (sl_id_list_length(data, bytes, offset, &length) < 0 ||
        *next > capacity || length > capacity - *next) {
        return -1;
    }
    for (i = 0; i < length; i++) {
        ids[*next + i] = (signed int) sl_be32(data + offset + i * 4);
    }
    *next += length;
    return 0;
}

int sl_setup_waypoints_measure(const unsigned char *data, size_t bytes,
                               const SlSetupWireHeader *header,
                               size_t *waypoints, size_t *id_words)
{
    size_t start;
    size_t end;
    size_t pos;
    size_t count = 0;
    size_t ids = 0;
    int span;

    if (!data || !waypoints || !id_words) {
        return -1;
    }
    span = sl_setup_wire_section_span(header, bytes, 0, &start, &end);
    if (span < 0) {
        return -1;
    }
    if (span == 0) {
        *waypoints = 0;
        *id_words = 0;
        return 0;
    }

    for (pos = start; end - pos >= 16; pos += 16) {
        unsigned int pad = sl_be32(data + pos);
        if (count == (size_t) -1) {
            return -1;
        }
        count++;
        if (pad == 0xffffffffu) {
            *waypoints = count;
            *id_words = ids;
            return 0;
        }
        {
            size_t length;
            if (sl_id_list_length(data, bytes,
                                  sl_be32(data + pos + 4), &length) < 0 ||
                length > (size_t) -1 - ids) {
                return -1;
            }
            ids += length;
        }
    }
    return -1;
}

int sl_setup_waypoints_decode(const unsigned char *data, size_t bytes,
                              const SlSetupWireHeader *header,
                              SlSetupHostWaypoint *waypoints,
                              size_t waypoint_capacity,
                              signed int *ids, size_t id_capacity)
{
    size_t needed_waypoints;
    size_t needed_ids;
    size_t start;
    size_t end;
    size_t pos;
    size_t record = 0;
    size_t id_next = 0;

    if (sl_setup_waypoints_measure(data, bytes, header,
                                   &needed_waypoints, &needed_ids) < 0 ||
        needed_waypoints > waypoint_capacity || needed_ids > id_capacity ||
        (needed_waypoints && !waypoints) || (needed_ids && !ids)) {
        return -1;
    }
    if (needed_waypoints == 0) {
        return 0;
    }
    if (sl_setup_wire_section_span(header, bytes, 0, &start, &end) != 1) {
        return -1;
    }

    for (pos = start; record < needed_waypoints; pos += 16, record++) {
        unsigned int pad;
        if (pos > end - 16) {
            return -1;
        }
        pad = sl_be32(data + pos);
        waypoints[record].pad_id = (signed int) pad;
        waypoints[record].group_num = (signed int) sl_be32(data + pos + 8);
        waypoints[record].dist = (signed int) sl_be32(data + pos + 12);
        if (pad == 0xffffffffu) {
            waypoints[record].neighbours = 0;
            break;
        }
        {
            unsigned int offset = sl_be32(data + pos + 4);
            size_t id_start = id_next;
            if (sl_copy_ids(data, bytes, offset, ids, id_capacity,
                            &id_next) < 0) {
                return -1;
            }
            waypoints[record].neighbours = ids + id_start;
        }
    }
    return id_next == needed_ids ? 0 : -1;
}

int sl_setup_waygroups_measure(const unsigned char *data, size_t bytes,
                               const SlSetupWireHeader *header,
                               size_t *waygroups, size_t *id_words)
{
    size_t start;
    size_t end;
    size_t pos;
    size_t count = 0;
    size_t ids = 0;
    int span;

    if (!data || !waygroups || !id_words) {
        return -1;
    }
    span = sl_setup_wire_section_span(header, bytes, 1, &start, &end);
    if (span < 0) {
        return -1;
    }
    if (span == 0) {
        *waygroups = 0;
        *id_words = 0;
        return 0;
    }

    for (pos = start; end - pos >= 12; pos += 12) {
        unsigned int neighbours = sl_be32(data + pos);
        size_t first_length;
        size_t second_length;
        if (count == (size_t) -1) {
            return -1;
        }
        count++;
        if (neighbours == 0) {
            *waygroups = count;
            *id_words = ids;
            return 0;
        }
        if (sl_id_list_length(data, bytes, neighbours, &first_length) < 0 ||
            sl_id_list_length(data, bytes, sl_be32(data + pos + 4),
                              &second_length) < 0 ||
            first_length > (size_t) -1 - ids ||
            second_length > (size_t) -1 - ids - first_length) {
            return -1;
        }
        ids += first_length + second_length;
    }
    return -1;
}

int sl_setup_waygroups_decode(const unsigned char *data, size_t bytes,
                              const SlSetupWireHeader *header,
                              SlSetupHostWaygroup *waygroups,
                              size_t waygroup_capacity,
                              signed int *ids, size_t id_capacity)
{
    size_t needed_groups;
    size_t needed_ids;
    size_t start;
    size_t end;
    size_t pos;
    size_t record = 0;
    size_t id_next = 0;

    if (sl_setup_waygroups_measure(data, bytes, header,
                                   &needed_groups, &needed_ids) < 0 ||
        needed_groups > waygroup_capacity || needed_ids > id_capacity ||
        (needed_groups && !waygroups) || (needed_ids && !ids)) {
        return -1;
    }
    if (needed_groups == 0) {
        return 0;
    }
    if (sl_setup_wire_section_span(header, bytes, 1, &start, &end) != 1) {
        return -1;
    }

    for (pos = start; record < needed_groups; pos += 12, record++) {
        unsigned int neighbours;
        size_t id_start;
        if (pos > end - 12) {
            return -1;
        }
        neighbours = sl_be32(data + pos);
        if (neighbours == 0) {
            waygroups[record].neighbours = 0;
            waygroups[record].waypoints = 0;
            waygroups[record].dist = 0;
            break;
        }
        waygroups[record].dist = (signed int) sl_be32(data + pos + 8);
        id_start = id_next;
        if (sl_copy_ids(data, bytes, neighbours, ids, id_capacity,
                        &id_next) < 0) {
            return -1;
        }
        waygroups[record].neighbours = ids + id_start;
        id_start = id_next;
        if (sl_copy_ids(data, bytes, sl_be32(data + pos + 4), ids,
                        id_capacity, &id_next) < 0) {
            return -1;
        }
        waygroups[record].waypoints = ids + id_start;
    }
    return id_next == needed_ids ? 0 : -1;
}

int sl_setup_paths_measure(const unsigned char *data, size_t bytes,
                           const SlSetupWireHeader *header,
                           size_t *paths, size_t *id_words)
{
    size_t start;
    size_t end;
    size_t pos;
    size_t count = 0;
    size_t ids = 0;
    int span;

    if (!data || !paths || !id_words) {
        return -1;
    }
    span = sl_setup_wire_section_span(header, bytes, 4, &start, &end);
    if (span < 0) {
        return -1;
    }
    if (span == 0) {
        *paths = 0;
        *id_words = 0;
        return 0;
    }

    for (pos = start; end - pos >= 8; pos += 8) {
        unsigned int list = sl_be32(data + pos);
        size_t length;
        if (count == (size_t) -1) {
            return -1;
        }
        count++;
        if (list == 0) {
            *paths = count;
            *id_words = ids;
            return 0;
        }
        if (sl_id_list_length(data, bytes, list, &length) < 0 ||
            length > (size_t) -1 - ids) {
            return -1;
        }
        ids += length;
    }
    return -1;
}

int sl_setup_paths_decode(const unsigned char *data, size_t bytes,
                          const SlSetupWireHeader *header,
                          SlSetupHostPath *paths, size_t path_capacity,
                          signed int *ids, size_t id_capacity)
{
    size_t needed_paths;
    size_t needed_ids;
    size_t start;
    size_t end;
    size_t pos;
    size_t record = 0;
    size_t id_next = 0;

    if (sl_setup_paths_measure(data, bytes, header,
                               &needed_paths, &needed_ids) < 0 ||
        needed_paths > path_capacity || needed_ids > id_capacity ||
        (needed_paths && !paths) || (needed_ids && !ids)) {
        return -1;
    }
    if (needed_paths == 0) {
        return 0;
    }
    if (sl_setup_wire_section_span(header, bytes, 4, &start, &end) != 1) {
        return -1;
    }

    for (pos = start; record < needed_paths; pos += 8, record++) {
        unsigned int list;
        size_t id_start;
        if (pos > end - 8) {
            return -1;
        }
        list = sl_be32(data + pos);
        if (list == 0) {
            paths[record].waypoints = 0;
            paths[record].id = 0;
            paths[record].is_loop = 0;
            paths[record].len = 0;
            break;
        }
        paths[record].id = data[pos + 4];
        paths[record].is_loop = data[pos + 5];
        paths[record].len = (unsigned short)
            (((unsigned int) data[pos + 6] << 8) | data[pos + 7]);
        id_start = id_next;
        if (sl_copy_ids(data, bytes, list, ids, id_capacity,
                        &id_next) < 0) {
            return -1;
        }
        paths[record].waypoints = ids + id_start;
    }
    return id_next == needed_ids ? 0 : -1;
}
