# Make a PR to nob since this function is useful.

- STATUS: OPEN
- PRIORITY: 100
- TAGS: nob, pr

```
bool nob_delete_directory(const char *path) {
    bool result = true;
    Nob_File_Paths children = {0};
    size_t mark = nob_temp_save();

    int type = nob_get_file_type(path);
    if (type < 0) nob_return_defer(false);

    if (type != NOB_FILE_DIRECTORY) {
        nob_return_defer(nob_delete_file(path));
    }

    if (!nob_read_entire_dir(path, &children)) nob_return_defer(false);

    for (size_t i = 0; i < children.count; ++i) {
        const char *name = children.items[i];
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        const char *child = nob_temp_sprintf("%s/%s", path, name);
        if (!nob_delete_directory(child)) nob_return_defer(false);
    }

    result = nob_delete_file(path);

defer:
    nob_da_free(children);
    nob_temp_rewind(mark);
    return result;
}
```
