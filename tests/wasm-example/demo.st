SIZE :: Vector2{50.0, 50.0};
position := Vector2{200.0, 200.0};
velocity := Vector2{280.0, 190.0};
index : i64 = 0;
rectangles: [30]Rectangle;
color := Color{0xFF, 0x18, 0x18, 0xFF};

struct Rectangle {
    position: Vector2;
    velocity: Vector2;
    size: Vector2;
    color: Color;
}

fn create_rectangle(x: f32, y: f32) -> Rectangle {
    return {
        position = Vector2{x, y},
        velocity = Vector2{
            random_speed() * random_sign(),
            random_speed() * random_sign()
        },
        size = SIZE,
        color = random_color()
    };
}

impl Rectangle {
    fn update_rectangle(self: *Self, dt: f32) {
        self.position.x += self.velocity.x * dt;
        self.position.y += self.velocity.y * dt;

        screen_width := cast(f32)GetScreenWidth();
        screen_height := cast(f32)GetScreenHeight();

        if self.position.x <= 0.0 {
            self.position.x = 0.0;
            self.velocity.x = abs(self.velocity.x);
            self.color = random_color();
        }
        else if self.position.x + self.size.x >= screen_width {
            self.position.x = screen_width - self.size.x;
            self.velocity.x = -abs(self.velocity.x);
            self.color = random_color();
        }

        if self.position.y <= 0.0 {
            self.position.y = 0.0;
            self.velocity.y = abs(self.velocity.y);
            self.color = random_color();
        }
        else if self.position.y + self.size.y >= screen_height {
            self.position.y = screen_height - self.size.y;
            self.velocity.y = -abs(self.velocity.y);
            self.color = random_color();
        }
    }
    fn draw_rectangle(self: *Self) {
        DrawRectangleV(self.position, self.size, self.color);
    }
}

fn random_color() -> Color {
    return Color{
        cast(u8)GetRandomValue(50, 255),
        cast(u8)GetRandomValue(50, 255),
        cast(u8)GetRandomValue(50, 255),
        0xFF
    };
}

fn random_speed() -> f32 { return cast(f32)GetRandomValue(150, 450); }
fn random_sign() -> f32 {
    if GetRandomValue(0, 1) == 0 { return -1.0; }
    return 1.0;
}

fn frame() {
    dt := GetFrameTime();
    if IsMousePressed(0) && index < rectangles.len {
        mouse := GetMousePosition();
        rectangles[index] = create_rectangle(mouse.x, mouse.y);
        index += 1;
    }

    for &obj: rectangles { obj.update_rectangle(dt); }

    BeginDrawing();
    defer EndDrawing();
    ClearBackground(Color{0x18, 0x18, 0x18, 0xFF});

    for obj: rectangles { obj.draw_rectangle(); }
}

fn main() {
    wasm := true;
    InitWindow(800, 600, "Electric Boggalo");
    SetTargetFPS(60);
    if wasm { raylib_js_set_entry(frame); }
    else { while true { frame(); } }
}

fn abs(value: f32) -> f32 {
    if value < 0.0 { return -value; }
    return value;
}

#load "raylib.st";
