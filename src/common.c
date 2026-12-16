/* Shared utilities: validate submit parameters and provide complete socket
 * reads/writes used by the three programs.
 */
#include "common.h"

bool validate_submit(int timeout, int priority) {
    if(timeout < 1 || priority < 0 || priority > 9) return false;
    return true;
}

// Sends all 'len' bytes. Returns 0 on success, -1 on error.
int write_all(int fd, const char *buf, int len) {
    int total = 0;
    while (total < len) {
        int n = write(fd, buf + total, len - total);
        if (n <= 0) return -1;
        total += n;
    }
    return 0;
}

// Reads all 'len' bytes. Returns 0 on success, -1 on error.
int read_all(int fd, char *buf, int len) {
    int total = 0;
    while (total < len) {
        int n = read(fd, buf + total, len - total);
        if (n <= 0) return -1;
        total += n;
    }
    return 0;
}
