#include "duration.h"
#include <stdio.h>

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    printf("%u\n", music_mp3_duration(argv[1]));
    return 0;
}
