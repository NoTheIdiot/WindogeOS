#include <stdio.h>
#include <stdlib.h>

int main(void) {
  char *message = malloc(8);
  if (!message)
    return 1;

  message[0] = 'O';
  message[1] = 'K';
  message[2] = '\0';
  if (message[0] != 'O')
    return 1;
  printf("CC_SMOKE_OK: %s %d\n", message, 42);
  free(message);
  return 0;
}
