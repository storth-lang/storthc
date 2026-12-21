struct Color { r: u8; g: u8; b: u8; a: u8; }
struct Vector2 { x: f32; y: f32; }

extern fn InitWindow(w: i32, h: i32, title: *char) -> void;
extern fn SetTargetFPS(fps: i32) -> void;
extern fn BeginDrawing() -> void;
extern fn EndDrawing() -> void;
extern fn ClearBackground(color: Color) -> void;
extern fn DrawRectangleV(p: Vector2, s: Vector2, color: Color) -> void;
extern fn GetFrameTime() -> f32;
extern fn GetScreenWidth() -> i32;
extern fn GetScreenHeight() -> i32;
extern fn raylib_js_set_entry(entry: fn()) -> void;
extern fn GetRandomValue(min: i32, max: i32) -> i32;
extern fn IsMousePressed(c: i32) -> bool;
extern fn GetMousePosition() -> Vector2;
