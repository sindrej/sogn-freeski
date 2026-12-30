// Platforms without sound output: the game runs silently.
#include "speaker.h"

void device_open(void) {}
void device_close(void) {}
bool device_in_front(void) { return true; }
void device_rest(uint32_t milliseconds) { (void)milliseconds; }
