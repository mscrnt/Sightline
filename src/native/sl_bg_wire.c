#include "sl_bg_wire.h"
#include <string.h>

static uint32_t sl_bg_be32(const unsigned char *data)
{
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) | data[3];
}

static int sl_bg_span(size_t bytes, size_t start, size_t length)
{
    return start <= bytes && length <= bytes - start;
}

static int sl_bg_ref(uint32_t token, size_t bytes, size_t *offset)
{
    if ((token >> 24) != 0x0f || (token & 0xffffff) >= bytes)
        return -1;
    *offset = token & 0xffffff;
    return 0;
}

int sl_bg_wire_header_read(const void *data, size_t bytes, size_t file_bytes,
                           sl_bg_wire_header *out)
{
    const unsigned char *p = (const unsigned char *)data;
    uint32_t first_point;
    sl_bg_wire_header h;
    if (!p || !out || file_bytes < bytes || !sl_bg_span(bytes, 0, 0x30) ||
        sl_bg_be32(p) != 0 ||
        sl_bg_ref(sl_bg_be32(p + 4), file_bytes, &h.rooms) < 0 ||
        sl_bg_ref(sl_bg_be32(p + 8), file_bytes, &h.portals) < 0 ||
        sl_bg_ref(sl_bg_be32(p + 12), file_bytes, &h.visibility) < 0 ||
        h.rooms < 0x14 || h.rooms > bytes - 0x1c ||
        sl_bg_ref(sl_bg_be32(p + h.rooms + 24), file_bytes, &h.prefix_bytes) < 0)
        return -1;
    first_point = sl_bg_be32(p + h.rooms + 24);
    if (first_point == 0 || h.prefix_bytes > file_bytes - 15 ||
        h.prefix_bytes < h.rooms + 48)
        return -1;
    h.prefix_bytes = (h.prefix_bytes + 15) & ~(size_t)15;
    if (h.portals >= h.prefix_bytes || h.visibility >= h.prefix_bytes)
        return -1;
    if (sl_bg_be32(p + 16)) {
        if (sl_bg_ref(sl_bg_be32(p + 16), file_bytes, &h.environment) < 0 ||
            h.environment >= h.prefix_bytes)
            return -1;
    } else {
        h.environment = 0;
    }
    *out = h;
    return 0;
}

int sl_bg_wire_room_read(const void *data, size_t bytes, size_t file_bytes,
                         const sl_bg_wire_header *header, size_t index,
                         sl_bg_wire_room *out)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t offset, i;
    uint32_t words[3];
    sl_bg_wire_room room;
    if (!p || !header || !out || header->rooms >= bytes ||
        index > (bytes - header->rooms) / 24 ||
        !sl_bg_span(bytes, header->rooms, 24) ||
        !sl_bg_span(bytes, header->rooms + index * 24, 24))
        return -1;
    p += header->rooms + index * 24;
    for (i = 0; i < 3; i++) {
        words[i] = sl_bg_be32(p + i * 4);
        if (words[i] && sl_bg_ref(words[i], file_bytes, &offset) < 0)
            return -1;
    }
    room.point = words[0];
    room.primary = words[1];
    room.secondary = words[2];
    for (i = 0; i < 3; i++) {
        uint32_t bits = sl_bg_be32(p + 12 + i * 4);
        memcpy(&room.position[i], &bits, sizeof(bits));
    }
    *out = room;
    return 0;
}

int sl_bg_wire_room_count(const void *data, size_t bytes, size_t file_bytes,
                          const sl_bg_wire_header *header, size_t *count)
{
    size_t i, limit;
    sl_bg_wire_room room;
    if (!data || !header || !count || header->rooms >= bytes)
        return -1;
    limit = (bytes - header->rooms) / 24;
    for (i = 1; i < limit; i++) {
        if (sl_bg_wire_room_read(data, bytes, file_bytes, header, i, &room) < 0)
            return -1;
        if (!room.primary) {
            *count = i + 1;
            return 0;
        }
    }
    return -1;
}

int sl_bg_wire_portal_read(const void *data, size_t bytes,
                           const sl_bg_wire_header *header, size_t index,
                           sl_bg_wire_portal *out)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t start, offset;
    uint32_t token;
    sl_bg_wire_portal portal;
    if (!p || !header || !out || header->portals >= bytes ||
        index > (bytes - header->portals) / 8)
        return -1;
    start = header->portals + index * 8;
    if (!sl_bg_span(bytes, start, 8))
        return -1;
    token = sl_bg_be32(p + start);
    if (!token) {
        if (sl_bg_be32(p + start + 4) != 0)
            return -1;
        memset(out, 0, sizeof(*out));
        return 0;
    }
    if (sl_bg_ref(token, bytes, &offset) < 0 ||
        !sl_bg_span(bytes, offset, 4))
        return -1;
    portal.points = p[offset];
    if (!portal.points || !sl_bg_span(bytes, offset + 4,
                                      (size_t)portal.points * 12))
        return -1;
    portal.polygon = offset;
    portal.room1 = p[start + 4];
    portal.room2 = p[start + 5];
    portal.controls1 = p[start + 6];
    portal.controls2 = p[start + 7];
    *out = portal;
    return 0;
}

int sl_bg_wire_portal_count(const void *data, size_t bytes,
                            const sl_bg_wire_header *header, size_t *count)
{
    size_t i, limit;
    sl_bg_wire_portal portal;
    if (!data || !header || !count || header->portals >= bytes)
        return -1;
    limit = (bytes - header->portals) / 8;
    for (i = 0; i < limit; i++) {
        if (sl_bg_wire_portal_read(data, bytes, header, i, &portal) < 0)
            return -1;
        if (!portal.points) {
            *count = i;
            return 0;
        }
    }
    return -1;
}
