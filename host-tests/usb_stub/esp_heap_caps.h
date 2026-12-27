#include <stdlib.h>
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_SPIRAM 4
#define heap_caps_calloc(n, s, c) calloc(n, s)
#define heap_caps_free(p) free(p)
#define heap_caps_get_free_size(c) 0u
