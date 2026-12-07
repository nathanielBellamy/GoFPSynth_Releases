/*
 * fb_params_json.c - The param tables as JSON (like midi-ranger's mr_params_json): scripts look
 * settings up by key; the VST3 editor generator places controls by key.
 *
 *   fb_params_json out.json
 *
 * {"engine": [...], "host": [...]}: each {key, id, name, short, scope, kind, min, max, def,
 * count, labels, steps}.
 */
#include <stdio.h>

#include "fb_engine.h"
#include "gf_host.h"

static void str(FILE *f, const char *s)
{
    fputc('"', f);
    for (; s && *s; s++) {
        if (*s == '"' || *s == '\\') fputc('\\', f);
        fputc(*s, f);
    }
    fputc('"', f);
}

static void table(FILE *f, const gf_param_table_t *t)
{
    static const char *kinds[] = {"float", "int", "list", "toggle"};
    fputs("[\n", f);
    for (size_t i = 0; i < t->count; i++) {
        const gf_param_t *p = &t->params[i];
        fprintf(f, "  {\"key\": ");
        str(f, p->key);
        fprintf(f, ", \"id\": %u, \"name\": ", p->id);
        str(f, p->name);
        fprintf(f, ", \"short\": ");
        str(f, p->short_name);
        fprintf(f, ", \"scope\": \"%s\", \"kind\": \"%s\", \"min\": %g, \"max\": %g, \"def\": %g, \"steps\": %u",
                p->scope == GF_SCOPE_PART ? "part" : "global", kinds[p->kind], (double)p->min, (double)p->max,
                (double)p->def, gf_param_steps(p));
        if (p->kind == GF_KIND_LIST) {
            fprintf(f, ", \"labels\": [");
            for (int k = 0; k < p->count; k++) {
                if (k) fputs(", ", f);
                str(f, p->labels[k]);
            }
            fputc(']', f);
        }
        fprintf(f, "}%s\n", i + 1 < t->count ? "," : "");
    }
    fputs("]", f);
}

int main(int argc, char **argv)
{
    FILE *f = argc > 1 ? fopen(argv[1], "w") : stdout;
    if (!f) return 1;
    fputs("{\"engine\": ", f);
    table(f, &fb_params);
    fputs(",\n\"host\": ", f);
    table(f, &gf_host_params);
    fputs("}\n", f);
    return f == stdout ? 0 : fclose(f) != 0;
}
