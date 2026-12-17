PI      :: 3.1415926535897932;
TAU     :: 6.2831853071795865;
E       :: 2.7182818284590452;
SQRT2   :: 1.4142135623730950;
DEG2RAD :: 0.0174532925199433;
RAD2DEG :: 57.2957795130823209;

fn abs(x: f64) -> f64 {
    if x < 0.0 then return -x;
    return x;
}

fn min(a: f64, b: f64) -> f64 {
    if a < b then return a;
    return b;
}

fn max(a: f64, b: f64) -> f64 {
    if a > b  then return a;
    return b;
}

fn clamp(val: f64, low: f64, high: f64) -> f64 {
    return max(low, min(val, high));
}


fn lerp(a: f64, b: f64, t: f64) -> f64 {
    return a + t * (b - a);
}

fn floor(x: f64) -> f64 {
    i := cast(i64)x;
    f := cast(f64)i;
    if x < f then return f - 1.0;
    return f;
}

fn ceil(x: f64) -> f64 {
    i := cast(i64)x;
    f := cast(f64)i;
    if (x > f) { return f + 1.0; }
    return f;
}

fn sqrt(x: f64) -> f64 {
    if x <= 0.0 then return 0.0;
    guess := x;
    for i: 0..16 {
        guess = 0.5 * (guess + x / guess);
    }
    return guess;
}

fn pow(base: f64, exp: i32) -> f64 {
    if exp == 0 then return 1.0;
    if exp < 0 then return 1.0 / pow(base, -exp);

    result : f64 = 1.0;
    b := base;
    e := exp;

    for i: 0..exp {
        result = result * base;
    }

    return result;
}

fn sin(x: f64) -> f64 {
    sum := x;
    term := x;
    x2 := x * x;

    for i: 1..6 {
        fi := cast(f64)i;
        denom := (2.0 * fi) *  (2.0 * fi + 1.0);
        term = -term * x2 / denom;
        sum = sum + term;
    }
    return sum;
}


fn cos(x: f64) -> f64 {
    sum : f64 = 1.0;
    term : f64 = 1.0;
    x2 := x * x;

    for i: 1..6 {
        fi := cast(f64)i;
        denom := (2.0 * fi - 1.0) *  (2.0 * fi);
        term = -term * x2 / denom;
        sum = sum + term;
    }
    return sum;
}


fn tan(x: f64) -> f64 {
    return sin(x) / cos(x);
}

fn sec(x: f64) -> f64 {
    return 1.0 / cos(x);
}

fn csc(x: f64) -> f64 {
    return 1.0 / sin(x);
}

fn cot(x: f64) -> f64 {
    return cos(x) / sin(x);
}

struct Vector2 {
    x: $T;
    y: $T;
}

impl Vector2 {
    fn add(self: *Self, v: $T) {
        self.x += v;
        self.y += v;
    }

    fn add(self: *Self, v: Self) {
        self.x += v.x;
        self.y += v.y;
    }

    fn (self: *Self, v: $T) {
        self.x -= v;
        self.y -= v;
    }

    fn (self: *Self, v: Self) {
        self.x -= v.x;
        self.y -= v.y;
    }

    fn mult(self: *Self, v: $T) {
        self.x *= v;
        self.y *= v;
    }

    fn mult(self: *Self, v: Self) {
        self.x *= v.x;
        self.y *= v.y;
    }


    fn div(self: *Self, v: $T) {
        self.x /= v;
        self.y /= v;
    }

    fn div(self: *Self, v: Self) {
        self.x /= v.x;
        self.y /= v.y;
    }
}
