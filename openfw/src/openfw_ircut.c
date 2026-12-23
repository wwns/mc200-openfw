#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <0|1> (0=day/night toggle)\n", argv[0]);
        return 1;
    }
    int mode = atoi(argv[1]);
    int fd = open("/dev/tmi8150b_ir_cut", O_WRONLY);
    if (fd < 0) {
        perror("open /dev/tmi8150b_ir_cut");
        return 1;
    }
    ssize_t n = write(fd, &mode, sizeof(int));
    if (n != sizeof(int)) {
        perror("write /dev/tmi8150b_ir_cut");
        close(fd);
        return 1;
    }
    close(fd);
    printf("ir_cut mode=%d OK\n", mode);
    return 0;
}
