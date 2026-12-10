// Test-only interposition in the Simulator app process. Keep Unix sockets available.
#include <errno.h>
#include <sys/socket.h>

static int deny_inet(int family, int type, int protocol) {
  if (family == AF_INET || family == AF_INET6) {
    errno = EPERM;
    return -1;
  }
  return socket(family, type, protocol);
}

__attribute__((used, section("__DATA,__interpose")))
static const struct { const void *replacement, *original; } rules[] = {
  {(const void*)deny_inet, (const void*)socket}
};
