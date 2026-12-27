/*
 * Safe SPI NOR MTD flasher for Mercusys MC200 (T23).
 * Erases, writes, and verifies each eraseblock, and refuses mtd0..mtd5 by default.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <mtd/mtd-user.h>

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s </dev/mtd7> </path/to/image.bin>\n", argv[0]);
        return 1;
    }
    const char *mtd_dev = argv[1];
    const char *img_path = argv[2];
    int allow_mtd4 = 0, raw_mode = 0;
    for (int i = 3; i < argc; ++i) {
        if (strcmp(argv[i], "--allow-mtd4") == 0) allow_mtd4 = 1;
        if (strcmp(argv[i], "--raw") == 0) raw_mode = 1;
    }

    if (strstr(mtd_dev, "mtd6") == NULL && strstr(mtd_dev, "mtd7") == NULL &&
        !(allow_mtd4 && strstr(mtd_dev, "mtd4") != NULL)) {
        fprintf(stderr, "Refusing to flash %s (only mtd6/mtd7 or mtd4 with --allow-mtd4 allowed).\n", mtd_dev);
        return 2;
    }

    int fd = open(mtd_dev, O_RDWR | O_SYNC);
    if (fd < 0) {
        perror("open mtd");
        return 1;
    }

    struct mtd_info_user info;
    if (ioctl(fd, MEMGETINFO, &info) != 0) {
        perror("MEMGETINFO");
        close(fd);
        return 1;
    }

    FILE *fp = fopen(img_path, "rb");
    if (!fp) {
        perror("fopen image");
        close(fd);
        return 1;
    }
    fseek(fp, 0, SEEK_END);
    long img_len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (img_len < 4096 || (uint64_t)img_len > info.size) {
        fprintf(stderr, "Invalid image size %ld (mtd size %u)\n", img_len, info.size);
        fclose(fp);
        close(fd);
        return 1;
    }

    if (!raw_mode && strstr(mtd_dev, "mtd4") == NULL) {
        uint8_t magic[4] = {0};
        if (fread(magic, 1, 4, fp) != 4 || memcmp(magic, "hsqs", 4) != 0) {
            fprintf(stderr, "Refusing non-SquashFS image (expected 'hsqs' magic).\n");
            fclose(fp);
            close(fd);
            return 3;
        }
        fseek(fp, 0, SEEK_SET);
    }

    uint32_t esz = info.erasesize;
    uint8_t *wbuf = (uint8_t *)malloc(esz);
    uint8_t *rbuf = (uint8_t *)malloc(esz);
    if (!wbuf || !rbuf) {
        fprintf(stderr, "OOM\n");
        free(wbuf);
        free(rbuf);
        fclose(fp);
        close(fd);
        return 1;
    }

    printf("[openfw_flash] Flashing %ld bytes -> %s (size=%u, erasesize=%u)\n",
           img_len, mtd_dev, info.size, esz);

    uint32_t off = 0;
    while (off < (uint32_t)img_len) {
        memset(wbuf, 0xFF, esz);
        size_t chunk = ((uint32_t)img_len - off < esz) ? ((uint32_t)img_len - off) : esz;
        if (fread(wbuf, 1, chunk, fp) != chunk) {
            fprintf(stderr, "Read error at offset 0x%x\n", off);
            return 1;
        }

        struct erase_info_user ei;
        ei.start = off;
        ei.length = esz;
        if (ioctl(fd, MEMERASE, &ei) != 0) {
            perror("MEMERASE");
            return 1;
        }

        if (lseek(fd, off, SEEK_SET) < 0 || write(fd, wbuf, esz) != (ssize_t)esz) {
            perror("write");
            return 1;
        }

        if (lseek(fd, off, SEEK_SET) < 0 || read(fd, rbuf, esz) != (ssize_t)esz) {
            perror("verify read");
            return 1;
        }

        if (memcmp(wbuf, rbuf, chunk) != 0) {
            fprintf(stderr, "VERIFY MISMATCH at offset 0x%x!\n", off);
            return 1;
        }

        off += esz;
        if ((off % (esz * 8)) == 0 || off >= (uint32_t)img_len) {
            printf("  verified %u / %ld bytes\n", (off > (uint32_t)img_len) ? (uint32_t)img_len : off, img_len);
            fflush(stdout);
        }
    }

    free(wbuf);
    free(rbuf);
    fclose(fp);
    close(fd);
    printf("[openfw_flash] SUCCESS!\n");
    return 0;
}
