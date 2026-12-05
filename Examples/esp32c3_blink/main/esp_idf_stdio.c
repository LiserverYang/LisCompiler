#include <stdio.h>

// Use ESP-IDF's <stdio.h> to resolve the calling task's stream.
FILE *lis_esp_idf_file(unsigned int stream)
{
    switch (stream) {
    case 0: return stdin;
    case 1: return stdout;
    case 2: return stderr;
    default: return NULL;
    }
}
