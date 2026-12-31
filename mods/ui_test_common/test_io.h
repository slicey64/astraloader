/* Bounded temporary logs and checked reads of input records. */
#ifndef A7III_TEST_IO_H
#define A7III_TEST_IO_H
#include "../cinema_common/cinema_sys.h"

#define TEST_LOG_LIMIT 65536u

static inline void test_log_write(const char *path, const char *buf, unsigned len)
{
    int fd = (int)cs_sc3(5, (long)path, CS_O_LOGAPPEND, 0644);
    if (fd < 0) return;
    /* Nonblocking flock prevents concurrent writers from exceeding the cap. */
    if (cs_sc3(143, fd, 6, 0) == 0) {
        long size = cs_sc3(19, fd, 0, 2);
        if (size >= 0 && (unsigned long)size <= TEST_LOG_LIMIT &&
            len <= TEST_LOG_LIMIT - (unsigned long)size)
            cs_sc3(4, fd, (long)buf, len);
        cs_sc3(143, fd, 8, 0);
    }
    cs_sc3(6, fd, 0, 0);
}

static inline void test_log_tag(const char *path, const char *tag, uint32_t value)
{
    char buf[48];
    unsigned n = 0;
    while (n < 30u && tag[n]) { buf[n] = tag[n]; ++n; }
    buf[n++] = ' ';
    for (int shift = 28; shift >= 0; shift -= 4) {
        unsigned d = (value >> shift) & 15u;
        buf[n++] = (char)(d < 10u ? '0' + d : 'a' + d - 10u);
    }
    buf[n++] = '\n';
    test_log_write(path, buf, n);
}

/* Read our own address space without dereferencing an untrusted pointer.
 * _llseek accepts a full 32-bit userspace address even above INT32_MAX. */
static inline int test_read_self(uint32_t addr, void *dst, unsigned len)
{
    int fd = (int)cs_sc3(5, (long)"/proc/self/mem", 0, 0);
    if (fd < 0) return 0;
    uint32_t position[2];
    long seek = cs_sc6(140, fd, 0, (long)addr, (long)position, 0, 0);
    long got = seek == 0 ? cs_sc3(3, fd, (long)dst, len) : -1;
    cs_sc3(6, fd, 0, 0);
    return got == (long)len;
}

/* Return 1 for our installed loader patch, 0 for different bytes, and -1
 * when the process cannot read the target. The loader owns the patch. */
static inline int test_hook_status(uint32_t base, const void *entry)
{
    uint32_t words[3];
    if (base > UINT32_MAX - 0x00883c7cu ||
        !test_read_self(base + 0x00883c7cu, words, sizeof(words))) return -1;
    return words[0] == 0xf004f8dfu && words[1] == 0xbf00bf00u &&
           words[2] == ((uint32_t)(uintptr_t)entry | 1u);
}

static inline unsigned test_on_line(char buf[40], uint32_t base, int hooked)
{
    const char prefix[] = "ON base=0x";
    const char suffix[] = " hooked=";
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof(prefix)-1; ++i) buf[n++] = prefix[i];
    for (int shift = 28; shift >= 0; shift -= 4) {
        unsigned d = (base >> shift) & 15u;
        buf[n++] = (char)(d < 10u ? '0' + d : 'a' + d - 10u);
    }
    for (unsigned i = 0; i < sizeof(suffix)-1; ++i) buf[n++] = suffix[i];
    buf[n++] = hooked < 0 ? '?' : hooked ? '1' : '0';
    buf[n++] = '\n';
    return n;
}

/* Prefer process_vm_readv. Older camera kernels may lack or deny it.
 * /proc/self/mem is a read-only fallback and still rejects invalid pages. */
static inline int test_read_event(const void *src, uint32_t dst[6])
{
    uintptr_t addr = (uintptr_t)src;
    if (addr < 0x10000u || (addr & 3u) || addr > UINT32_MAX - 24u) return 0;
    struct { void *base; unsigned long len; } local = {dst, 24}, remote = {(void *)src, 24};
    long pid = cs_sc3(20, 0, 0, 0); /* getpid */
    long result = pid > 0 ? cs_sc6(376, pid, (long)&local, 1, (long)&remote, 1, 0) : -1;
    if (result == 24) return 1;
    if (result == -38 || result == -1 || result == -13) /* ENOSYS, EPERM, EACCES */
        return test_read_self((uint32_t)addr, dst, 24);
    return 0;
}
#endif
