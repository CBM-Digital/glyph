// This library is loaded separately so socket() goes through dyld interposition.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

__attribute__((constructor)) static void verify_network(void) {
  const int families[] = {AF_INET, AF_INET6};
  const int types[] = {SOCK_STREAM, SOCK_DGRAM};
  for (int i = 0; i < 2; ++i) {
    for (int j = 0; j < 2; ++j) {
      if (socket(families[i], types[j], 0) != -1 || errno != EPERM) _exit(70);
    }
  }
  FILE* marker = fopen(getenv("GLYPH_NETWORK_MARKER"), "w");
  if (!marker) _exit(71);
  fprintf(marker, "%d", getpid());
  fclose(marker);
}
