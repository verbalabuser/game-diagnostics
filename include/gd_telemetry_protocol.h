#ifndef GD_TELEMETRY_PROTOCOL_H
#define GD_TELEMETRY_PROTOCOL_H

#include <stdint.h>

#define GD_TELEMETRY_MAGIC UINT32_C(0x4744544C)
#define GD_TELEMETRY_VERSION_MAJOR 1u
#define GD_TELEMETRY_VERSION_MINOR 0u
#define GD_TELEMETRY_MAX_MESSAGE_BYTES 65536u
#define GD_TELEMETRY_MAX_ENTITIES 256u
#define GD_TELEMETRY_NAME_BYTES 32u
#define GD_TELEMETRY_MAX_VIEWPORT 16384u

/* Local named pipe, message mode, current user + SYSTEM only, no remote clients. */
#define GD_TELEMETRY_PIPE_PATH L"\\\\.\\pipe\\GdDiagLab.Telemetry"

enum gd_telemetry_message_type {
    GD_TELEMETRY_HELLO = 1,     /* viewer -> simulator, gd_telemetry_hello payload */
    GD_TELEMETRY_HELLO_ACK = 2, /* simulator -> viewer, gd_telemetry_hello payload */
    GD_TELEMETRY_SNAPSHOT = 3   /* simulator -> viewer, snapshot + entities */
};

/* gd_telemetry_hello.status in HELLO_ACK. Anything but OK is followed by a close. */
enum gd_telemetry_hello_status {
    GD_TELEMETRY_HELLO_OK = 0,
    GD_TELEMETRY_HELLO_VERSION_MISMATCH = 1, /* ACK header carries the simulator's version */
    GD_TELEMETRY_HELLO_BAD_REQUEST = 2,
    GD_TELEMETRY_HELLO_CAPACITY = 3          /* viewer's max_entities is below the entity count */
};

/*
 * Framing: one pipe message = one header + payload_bytes of payload.
 * Wire fields are ordered to avoid implicit padding on x64. Integers and
 * floats are little-endian IEEE-754; a receiver must validate lengths before
 * reading payloads and reject non-finite floats. Reserved fields are zero.
 */
typedef struct gd_telemetry_header {
    uint32_t magic;
    uint16_t version_major;
    uint16_t version_minor;
    uint32_t message_type;
    uint32_t payload_bytes;
    uint64_t sequence;         /* per simulator process, +1 per message produced */
    uint64_t simulation_ticks; /* fixed 60 Hz ticks since simulator start */
} gd_telemetry_header;

typedef struct gd_telemetry_hello {
    uint32_t max_entities; /* HELLO: most the viewer accepts; ACK: most the simulator sends */
    uint32_t status;       /* HELLO: 0; ACK: gd_telemetry_hello_status */
} gd_telemetry_hello;

/*
 * SNAPSHOT payload: gd_telemetry_snapshot followed by entity_count
 * gd_telemetry_entity records. payload_bytes must equal exactly
 * sizeof(snapshot) + entity_count * sizeof(entity).
 * Matrices are row-major for row vectors: clip = world * view * projection,
 * left-handed, depth 0..1. Angles are radians.
 */
typedef struct gd_telemetry_snapshot {
    uint32_t viewport_width;   /* 1..GD_TELEMETRY_MAX_VIEWPORT */
    uint32_t viewport_height;  /* 1..GD_TELEMETRY_MAX_VIEWPORT */
    float camera_position[3];
    float camera_yaw;          /* about +Y; 0 looks along +Z */
    float camera_pitch;        /* positive looks up */
    float fov_y;               /* vertical field of view, (0, pi) */
    float near_z;              /* > 0 */
    float far_z;               /* > near_z */
    float view[16];
    float projection[16];
    uint32_t entity_count;     /* <= negotiated max_entities */
    uint32_t reserved;
} gd_telemetry_snapshot;

typedef struct gd_telemetry_entity {
    uint32_t id;               /* stable, unique within a snapshot */
    uint16_t team;
    uint16_t name_bytes;       /* <= GD_TELEMETRY_NAME_BYTES */
    char name[GD_TELEMETRY_NAME_BYTES]; /* UTF-8, not NUL-terminated, no control characters */
    float health;              /* 0..max_health */
    float max_health;          /* > 0 */
    float center[3];           /* world space */
    float dimensions[3];       /* full extents, each > 0 */
    float velocity[3];         /* world units per second */
    uint32_t reserved;
} gd_telemetry_entity;

#if defined(__cplusplus)
static_assert(sizeof(gd_telemetry_header) == 32, "telemetry header ABI changed");
static_assert(sizeof(gd_telemetry_hello) == 8, "telemetry hello ABI changed");
static_assert(sizeof(gd_telemetry_snapshot) == 176, "telemetry snapshot ABI changed");
static_assert(sizeof(gd_telemetry_entity) == 88, "telemetry entity ABI changed");
static_assert(sizeof(gd_telemetry_header) + sizeof(gd_telemetry_snapshot) +
                  GD_TELEMETRY_MAX_ENTITIES * sizeof(gd_telemetry_entity) <= GD_TELEMETRY_MAX_MESSAGE_BYTES,
              "a full snapshot must fit in one message");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(gd_telemetry_header) == 32, "telemetry header ABI changed");
_Static_assert(sizeof(gd_telemetry_hello) == 8, "telemetry hello ABI changed");
_Static_assert(sizeof(gd_telemetry_snapshot) == 176, "telemetry snapshot ABI changed");
_Static_assert(sizeof(gd_telemetry_entity) == 88, "telemetry entity ABI changed");
#endif

#endif
