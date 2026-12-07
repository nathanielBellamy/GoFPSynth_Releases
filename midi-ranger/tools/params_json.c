/*
 * params_json - print the parameter table (src/core/params.h) as JSON, for
 * scripts: src/platform/vst3/resource/gen_uidesc.py looks parameter IDs up by
 * key here instead of copying numbers. Built with the host / VST3 presets.
 *
 *   build/host/mr_params_json [out.json]     (default: stdout)
 */
#include <stdio.h>

#include "params.h"

static void str(const char *s)
{
    putchar('"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') putchar('\\');
        putchar(*s); /* UTF-8 passes through: JSON allows it */
    }
    putchar('"');
}

int main(int argc, char **argv)
{
    if (argc > 1 && !freopen(argv[1], "w", stdout)) {
        perror(argv[1]);
        return 1;
    }
    printf("[\n");
    for (size_t i = 0; i < param_count(); i++) {
        const param_desc_t *d = param_at(i);
        printf("  {\"key\": ");
        str(d->key);
        printf(", \"id\": %u, \"instances\": %u, \"count\": %u, \"name\": ", d->id,
               param_instances(d), d->count);
        str(d->name);
        printf(", \"short\": ");
        str(d->short_name);
        printf(", \"toggle\": %s, \"values\": [", (d->flags & PARAM_FLAG_TOGGLE) ? "true" : "false");
        for (uint8_t v = 0; v < d->count; v++) {
            char buf[64];
            param_format(d, v, buf, sizeof buf);
            if (v) printf(", ");
            str(buf);
        }
        printf("]}%s\n", i + 1 < param_count() ? "," : "");
    }
    printf("]\n");
    return 0;
}
