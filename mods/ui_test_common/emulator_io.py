"""Small Linux syscall models for offline Unicorn tests."""
import struct


class SelfMemory:
    """Model the read-only /proc/self/mem descriptor used by the tests."""
    fd = 99

    def __init__(self):
        self.position = 0
        self.denied = False

    def syscall(self, uc, nr, a, b, c, d):
        if nr == 5 and bytes(uc.mem_read(a, 15)).split(b'\0', 1)[0] == b'/proc/self/mem':
            return -13 if self.denied else self.fd
        if a != self.fd:
            return None
        if nr == 140:
            self.position = c
            uc.mem_write(d, struct.pack('<II', c, 0))
            return 0
        if nr == 3:
            try:
                data = bytes(uc.mem_read(self.position, c))
                uc.mem_write(b, data)
                self.position += len(data)
                return len(data)
            except Exception:
                return -14
        if nr == 6:
            return 0
        return None


def read_self_iovec(uc, local_iov, remote_iov):
    try:
        dst, n = struct.unpack('<II', uc.mem_read(local_iov, 8))
        src, size = struct.unpack('<II', uc.mem_read(remote_iov, 8))
        if n != size or n > 4096:
            return -22
        uc.mem_write(dst, bytes(uc.mem_read(src, n)))
        return n
    except Exception:
        return -14
