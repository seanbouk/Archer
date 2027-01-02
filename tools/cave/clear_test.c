/* cv_clear (the shadows, and what goes on the map) against looking every 3 cm along the line. Usage: tools/cave/walk_test.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "cave.h"
#include "cave_data.h"

int main(int argc, char **argv)
{
    static cv_world w;
    char path[300];
    (void)argc;
    snprintf(path, 300, "%s/cd/CAVE.DAT", argv[1]);
    FILE *f = fopen(path, "rb"); uint8_t *dat = malloc(CV_DAT_BYTES);
    if (!f || fread(dat, 1, CV_DAT_BYTES, f) != CV_DAT_BYTES) { printf("no CAVE.DAT\n"); return 1; }
    fclose(f);
    srand(5);
    int n = 0, lit = 0, leaks = 0, lost = 0;
    while (n < 40000) {
        const int s = rand() % CV_TOUR, c = cv_tour_chunk[s];
        memset(&w, 0, sizeof(w));
        for (int i = 0; i < cv_chunk[c].loads; i++) { const cv_index *x = &cv_chunk[cv_chunk[c].load[i]]; w.at[i] = (cv_loaded){ x, dat + x->sector * 2048 }; }
        #define R(m) (rand() % (2 * (m)) - (m))
        for (int k = 0; k < 50; k++) {
            const vec_t a = { cv_tour[s * 3] + R(9000), cv_tour[s * 3 + 1] + 1200 + R(3000), cv_tour[s * 3 + 2] + R(9000) };
            const vec_t b = { cv_tour[s * 3] + R(3000), cv_tour[s * 3 + 1] + 1200 + R(800), cv_tour[s * 3 + 2] + R(3000) };
            if (cv_dist(&w, a) < 300 || cv_dist(&w, b) < 90) continue;
            const double L = sqrt(pow(a.x - b.x, 2) + pow(a.y - b.y, 2) + pow(a.z - b.z, 2));
            if (L < 1000 || L > 17000) continue;
            int least = 9999;
            for (double t = 0; t < L - 450; t += 30) {
                const vec_t p = { a.x + (b.x - a.x) * t / L, a.y + (b.y - a.y) * t / L, a.z + (b.z - a.z) * t / L };
                const int d = cv_dist(&w, p);
                if (d < least) least = d;
            }
            const int got = (int)cv_clear(&w, 0, a, b), is = least > -60;
            n++; lit += is;
            if (least < -250 && got > 128) leaks++;             /* light through solid rock */
            if (least > 120 && got < 128) lost++;               /* dark with nothing in the way */
        }
    }
    printf("%d lines, %d%% clear; through rock %d, wrongly dark %d: %s\n", n, lit * 100 / n, leaks, lost, leaks * 200 > n || lost * 200 > n ? "FAIL" : "PASS");
    return leaks * 200 > n || lost * 200 > n;
}
