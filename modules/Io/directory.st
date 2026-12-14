// TODO: Logging errors and correct results.

struct Linux { }
pub trait Directory($T) {
    self = *$T;
    fn read(self: *Self, path : string) -> ([]string, bool);
    fn get_current(self: *Self) -> Option(string);
    fn create(self: *Self, path: string) -> bool;
}

pub dir := Directory(Linux) {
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
            if entry == null then break;
            array_add(&directory, to_string(entry.d_name.ptr));
        }

        return directory, true;
    }

    fn get_current(self: *Self) -> Option(string) {
        buf: [256]char;
        directory := getcwd(buf.ptr, cast(u64)buf.len);
        if directory == null then return .None;
        return .Some(to_string(directory));
    }
};
