#ifndef PHONECAM_SHM_H
#define PHONECAM_SHM_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <sddl.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PHONECAM_SHM_MAGIC   0x4D414350u /* 'PCAM' */
#define PHONECAM_SHM_VERSION 1u

#define PHONECAM_SHM_NAME    L"Local\\PhoneCamVideoShm"
#define PHONECAM_EVENT_NAME  L"Local\\PhoneCamFrameEvent"

#define PHONECAM_MAX_W       4096u
#define PHONECAM_MAX_H       3072u
#define PHONECAM_SLOT_BYTES  (PHONECAM_MAX_W * PHONECAM_MAX_H * 3u / 2u)
#define PHONECAM_HEADER_SIZE 128u
#define PHONECAM_TOTAL_SHM_BYTES (PHONECAM_HEADER_SIZE + 2u * PHONECAM_SLOT_BYTES)

typedef struct PhoneCamShmHeader {
    uint32_t magic;
    uint32_t version;
    volatile LONG active_slot;    /* 0 or 1 */
    volatile LONG receiver_alive; /* 1 when streaming receiver is active */
    volatile LONG slot_gen[2];    /* Odd while writer updates slot, even when stable */
    uint32_t width;               /* Current YUV420p frame width (even) */
    uint32_t height;              /* Current YUV420p frame height (even) */
    uint32_t fps_num;             /* Hint FPS numerator */
    uint32_t fps_den;             /* Hint FPS denominator */
    uint64_t frame_id;            /* Monotonically increasing frame counter */
    uint64_t timestamp_qpc;       /* QueryPerformanceCounter at publish */
    uint32_t slot_bytes;          /* PHONECAM_SLOT_BYTES */
    uint32_t header_bytes;        /* PHONECAM_HEADER_SIZE */
    uint8_t  reserved[64];
} PhoneCamShmHeader;

static inline void phonecam_memory_barrier(void) {
#ifdef _MSC_VER
    MemoryBarrier();
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static inline uint8_t *phonecam_shm_slot(PhoneCamShmHeader *hdr, uint32_t slot_idx) {
    return ((uint8_t *)hdr) + hdr->header_bytes + (size_t)(slot_idx & 1u) * (size_t)hdr->slot_bytes;
}

/*
 * Builds a permissive SECURITY_ATTRIBUTES granting read/write/sync access to
 * World (Everyone) and ALL APPLICATION PACKAGES (AC) so sandboxed capture
 * processes (Chrome/Edge/Discord/Store apps) can map the receiver's shared memory.
 */
static inline BOOL phonecam_create_permissive_sa(SECURITY_ATTRIBUTES *sa) {
    if (!sa) return FALSE;
    sa->nLength = sizeof(SECURITY_ATTRIBUTES);
    sa->lpSecurityDescriptor = NULL;
    sa->bInheritHandle = FALSE;
    return ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:(A;;GA;;;WD)(A;;GA;;;AC)",
        SDDL_REVISION_1,
        &sa->lpSecurityDescriptor,
        NULL
    );
}

static inline void phonecam_free_sa(SECURITY_ATTRIBUTES *sa) {
    if (sa && sa->lpSecurityDescriptor) {
        LocalFree(sa->lpSecurityDescriptor);
        sa->lpSecurityDescriptor = NULL;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* PHONECAM_SHM_H */
