#include <sys/time.h>
#include <stdlib.h>
#include <stdio.h>
int main(int argc, char **argv) {
    struct timeval tv = {0, 0};
    if (argc < 2) return 1;
    tv.tv_sec = strtol(argv[1], NULL, 10);
    if (settimeofday(&tv, NULL) != 0) { perror("settimeofday"); return 1; }
    printf("time set to %ld\n", (long)tv.tv_sec);
    return 0;
}
