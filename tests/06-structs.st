struct Person {
    name: string;
    age : i32;
}

fn rename_person(p: *Person, name: string) {
    p.name = name;
}

pub fn main() -> i32 {
    p := Person {
        age = 28,
        name = "Pogmega",
    };

    print("Before mode => {}\n", p.name);

    rename_person(&p, "Urmom");
    print("After mode => {}\n", p.name);

    pp := Person { "Hallo", 3445, };
    print("Designated => {}\n", pp);

    return 0;
}

#import "Prelude";

