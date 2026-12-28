// TASK(20261217-201323): Logging errors and correct results.

struct Linux { }
trait Directory($T) {
    self = *$T;
    fn read(self: *Self, path : string) -> ([]string, bool);
    fn get_current(self: *Self) -> Option(string);
    fn change(self: *Self, path: string) -> bool;
    fn type(self: *Self, path: string) -> Path_Kind;
    fn create(self: *Self, path: string) -> bool;
}

enum Path_Kind {
    Invalid_Path;
    File;
    Directory;
    Sym_Link;
}

dir := Directory(Linux) {
    fn read(self: *Self, path : string) -> ([]string, bool) {
        directory: [..]string;
        dire := opendir(path);
        if dire == null {
            log_error("Could not read directory {}", path);
            return directory, false;
        }

        defer closedir(dire);
        while true {
            entry := readdir(dire);
            if entry == null { break; }
            array_add(&directory, to_string(entry.d_name.ptr, copy = true));
        }

        return directory, true;
    }

    fn get_current(self: *Self) -> Option(string) {
        buf: [256]char;
        directory := getcwd(buf.ptr, cast(u64)buf.len);
        if directory == null { return .None; }
        return .Some(to_string(directory));
    }

    fn change(self: *Self, path: string) -> bool {
        if chdir(path) != 0 {
            log_error("Could not change directory to {}", path);
            return false;
        }
        return true;
    }

    // TODO Use syscall to check the stat of the file
    fn type(self: *Self, path: string) -> Path_Kind {
        statbuf: stat;
        if lstat(path, &statbuf) < 0 {
            log_error("Could not get stat of file {}: {}", path, errno());
        }

        if (S_ISREG(statbuf.st_mode)) { return .File; }
        if (S_ISDIR(statbuf.st_mode)) { return .Directory; }
        if (S_ISLNK(statbuf.st_mode)) { return .Sym_Link; }

        return .Invalid_Path;
    }

    fn create(self: *Self, path: string) -> bool {
        if (mkdir(path, 0755) == 0) { return true; }

        if (*__errno_location() == EEXIST) {
            st: stat;
            if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
                return true;
            }
        }

        return false;
    }
};
