#include "boz/boz_runtime.h"

unsigned int _pthread_stack_default_user = 2 * 1024 * 1024;
unsigned int _newlib_heap_size_user = 256 * 1024 * 1024;


int main(void) { return boz_runtime_main(); }
