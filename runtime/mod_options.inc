// Option IDs are ULIDs. Keep the manifest buffer with the scan so the rows can borrow its strings.
static const char *initial_options;

static char *option_field(char **cursor, char delimiter) {
    char *start = *cursor;
    if (!start) return NULL;
    char *end = strchr(start, delimiter);
    if (end) *end++ = 0;
    *cursor = end;
    return start;
}

static int option_entry(const char *entry, const char *name) {
    size_t n = strlen(name);
    return !strncmp(entry, name, n) && entry[n] == '=';
}

static void load_options(ModInfo *m) {
    char path[2100];
    if (snprintf(path, sizeof path, "%s", m->romfs) >= (int)sizeof path) return;
    char *slash = strrchr(path, '/');
    if (!slash) return;
    strcpy(slash + 1, "options.tsv");
    uint64_t size;
    char *text = (char *)plat_file_read(path, &size);
    if (!text) return;
    int count = 0;
    for (char *p = text; *p; p++)
        if (*p == '\n') count++;
    ModOption *rows = calloc((size_t)count + 1, sizeof *rows);
    if (!rows) { free(text); return; }
    char *cursor = text, *line, *group = NULL, *type = NULL, *gid = NULL;
    while ((line = option_field(&cursor, '\n'))) {
        line[strcspn(line, "\r")] = 0;
        char *kind = option_field(&line, '\t'), *key = option_field(&line, '\t');
        if (!key) continue;
        if (!strcmp(kind, "G")) {
            gid = key;
            type = option_field(&line, '\t');
            group = line;
        } else if (!strcmp(kind, "O") && group && !strcmp(gid, key)) {
            char *id = option_field(&line, '\t'), *def = option_field(&line, '\t'), *name = option_field(&line, '\t');
            if (!line || strlen(id) != 26 || strspn(id, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ") != 26) continue;
            rows[m->option_count++] = (ModOption){group, name, line, id, !strncmp(type, "Single", 6),
                                                  strstr(type, "Required") != NULL, !strcmp(def, "1"), 0};
        }
    }
    if (!m->option_count) { free(rows); free(text); return; }
    m->options = rows;
    char *copy = strdup(initial_options), *next = copy, *entry, *selection = NULL;
    while ((entry = option_field(&next, '|')))
        if (option_entry(entry, m->name)) selection = entry + strlen(m->name) + 1;
    m->custom_options = selection != NULL;
    while (selection) {
        char *id = option_field(&selection, ',');
        for (int i = 0; i < m->option_count; i++)
            if (!strcasecmp(id, rows[i].id)) rows[i].selected = 1;
    }
    free(copy);
    for (int i = 0; i < m->option_count;) {
        int end = i, picked = 0;
        while (end < m->option_count && rows[end].group == rows[i].group) {
            ModOption *o = &rows[end++];
            if (!m->custom_options) o->selected = o->is_default;
            if (picked && o->single) o->selected = 0;
            picked += o->selected;
        }
        if (!picked && rows[i].required) {
            for (int j = i; j < end; j++) picked += (rows[j].selected = rows[j].is_default);
            if (!picked) rows[i].selected = 1;
        }
        i = end;
    }
}

int mods_select_option(int index, int option) {
    ModInfo *m = mods_at(index);
    if (!m || !m->options || option < -1 || option >= m->option_count) return 0;
    const char *current = cfg_get("TOTK_MODS_OPTIONS");
    char *copy = strdup(current ? current : "");
    char *value = calloc(strlen(current ? current : "") + strlen(m->name) + 27u * m->option_count + 3, 1);
    if (!copy || !value) { free(copy); free(value); return 0; }
    char *next = copy, *entry;
    while ((entry = option_field(&next, '|'))) {
        if (!*entry || option_entry(entry, m->name)) continue;
        if (*value) strcat(value, "|");
        strcat(value, entry);
    }
    free(copy);
    if (option == -1) {
        for (int i = 0; i < m->option_count; i++) m->options[i].selected = m->options[i].is_default;
    } else {
        ModOption *o = &m->options[option];
        int others = 0;
        for (int i = 0; i < m->option_count; i++) {
            ModOption *other = &m->options[i];
            if (other == o || other->group != o->group) continue;
            if (o->single && !o->selected) other->selected = 0;
            others += other->selected;
        }
        if (o->selected && o->required && !others) { free(value); return 0; }
        o->selected = !o->selected;
        if (*value) strcat(value, "|");
        strcat(value, m->name);
        strcat(value, "=");
        int written = 0;
        for (int i = 0; i < m->option_count; i++) {
            if (!m->options[i].selected) continue;
            if (written++) strcat(value, ",");
            strcat(value, m->options[i].id);
        }
    }
    m->custom_options = option >= 0;
    cfg_set("TOTK_MODS_OPTIONS", value);
    free(value);
    return 1;
}
