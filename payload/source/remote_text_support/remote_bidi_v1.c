/* USB-installed, persistent bidi worker. No hardware access; stdin EOF exits.
 * Protocol v1 uses native uint32_t words between binaries for the same platform.
 * Both sides cap a request at 512 Unicode scalars. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define SB_CONFIG_UNITY
#include "../vendor/sheenbidi/Source/SheenBidi.c"
#define FB_TEXT_MAX 512
static int text_control(uint32_t cp) {
    return cp < 32 || cp == 0x7F || cp == 0x200E || cp == 0x200F || (cp >= 0x202A && cp <= 0x202E) ||
           (cp >= 0x2066 && cp <= 0x2069);
}
static size_t reorder(uint32_t *logical, size_t n, uint32_t *out, size_t cap) {
    SBCodepointSequence seq = {SBStringEncodingUTF32, logical, n};
    SBAlgorithmRef alg = SBAlgorithmCreate(&seq);
    SBParagraphRef para = alg ? SBAlgorithmCreateParagraph(alg, 0, n, SBLevelDefaultLTR) : NULL;
    SBLineRef line = para ? SBParagraphCreateLine(para, 0, n) : NULL;
    size_t count = 0;
    if (line) {
        /* Mirroring belongs to the resolved level (parentheses in Hebrew, not numbers). */
        uint32_t mirrored[FB_TEXT_MAX];
        memcpy(mirrored, logical, n * sizeof(*out));
        SBMirrorLocatorRef ml = SBMirrorLocatorCreate();
        if (ml) {
            SBMirrorLocatorLoadLine(ml, line, logical);
            while (SBMirrorLocatorMoveNext(ml)) {
                const SBMirrorAgent *m = SBMirrorLocatorGetAgent(ml);
                if (m->index < n) mirrored[m->index] = m->mirror;
            }
            SBMirrorLocatorRelease(ml);
        }
        const SBRun *runs = SBLineGetRunsPtr(line);
        for (SBUInteger r = 0; r < SBLineGetRunCount(line); r++) {
            for (SBUInteger j = 0; j < runs[r].length && count < cap; j++) {
                size_t i = runs[r].offset + ((runs[r].level & 1) ? runs[r].length - 1 - j : j);
                if (i < n && !text_control(mirrored[i])) out[count++] = mirrored[i];
            }
        }
        SBLineRelease(line);
    } else {
        memcpy(out, logical, n * sizeof(*out));
        count = n;
    }
    if (para) SBParagraphRelease(para);
    if (alg) SBAlgorithmRelease(alg);
    return count;
}
int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "--protocol-v1")) return 2;
    const uint32_t hello = 0x484E4701;
    if (fwrite(&hello, sizeof(hello), 1, stdout) != 1 || fflush(stdout)) return 1;
    uint32_t input[512], output[512], n;
    while (fread(&n, sizeof(n), 1, stdin) == 1) {
        if (!n || n > 512 || fread(input, sizeof(*input), n, stdin) != n) return 1;
        for (uint32_t i = 0; i < n; i++)
            if (input[i] > 0x10ffff || (input[i] >= 0xd800 && input[i] <= 0xdfff)) return 1;
        uint32_t count = reorder(input, n, output, 512);
        if (fwrite(&count, sizeof(count), 1, stdout) != 1 ||
            fwrite(output, sizeof(*output), count, stdout) != count || fflush(stdout))
            return 1;
    }
    return 0;
}
