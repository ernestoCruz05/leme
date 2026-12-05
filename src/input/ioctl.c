#define _DEFAULT_SOURCE

#include "input/internal.h"

#include <sys/syscall.h>
#include <unistd.h>

bool leme_input_ioctl(int fd, unsigned long request, void *arg) {
  const long descriptor = fd;
  return syscall(SYS_ioctl, descriptor, request, arg) >= 0;
}
