/* fsck.brkf - check (and optionally repair) a BRKF volume. The volume must not be mounted.
 *   fsck.brkf [-r] image-or-device
 * Exit status: 0 clean, 1 problems remain, 2 usage or I/O error. */
#include "hostio.h"

static void report(void *ctx, const char *msg) { (void)ctx; printf("  %s\n", msg); }

int main(int argc, char **argv) {
    int repair = 0;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r")) repair = 1;
        else if (argv[i][0] != '-') path = argv[i];
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    if (!path) { fprintf(stderr, "usage: fsck.brkf [-r] image-or-device\n"); return 2; }

    hostdisk_t d; brkf_io_t io;
    if (host_open(&d, &io, path, repair) != 0) return 2;
    brkf_fsck_result_t res;
    int r = brkf_fsck(&io, repair, report, NULL, &res);
    fclose(d.f);
    printf("%s: %llu inodes (%llu files, %llu directories, %llu symlinks), %llu blocks in use\n", path,
           (unsigned long long)res.inodes_used, (unsigned long long)res.files, (unsigned long long)res.dirs,
           (unsigned long long)res.symlinks, (unsigned long long)res.blocks_used);
    if (r < 0) { printf("check could not be completed: %s\n", brkf_strerror(r)); return 2; }
    if (res.problems_found == 0) { printf("clean\n"); return 0; }
    printf("%u problem(s) found, %u fixed%s\n", res.problems_found, res.problems_fixed,
           repair ? "" : " (run with -r to repair)");
    return r > 0 ? 1 : 0;
}
