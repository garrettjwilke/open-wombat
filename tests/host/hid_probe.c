/* Host CLI used by test_hid_corpus.py: one descriptor hex line in, parser
 * summary line out. Not part of the firmware. */

#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "usb/hid_report.h"

int main(void)
{
    char line[4096];

    while (fgets(line, sizeof(line), stdin)) {
        uint8_t desc[1024];
        int n = 0;
        char *p = line;
        while (*p && n < (int)sizeof(desc)) {
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
                p++;
            if (!*p)
                break;
            unsigned v = 0;
            if (sscanf(p, "%2x", &v) != 1)
                break;
            desc[n++] = (uint8_t)v;
            p += 2;
        }
        hid_report_map_t map;
        int ok = hid_parse_report_descriptor(desc, n, &map);
        printf("%d %d %d %d %d %d %d\n", ok, map.valid, map.kind,
               map.kinds, map.report_id, map.buttons_count, map.axis_mask);
    }
    return 0;
}
