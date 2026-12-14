enum Keyword {
    Pub;
    Fn;
    Count;
}

fn keyword_list() -> []string {
    // TODO: Use temporary allocator
    keywords :[..]string;
    for i: 0..cast(i32)Keyword.Count {
        name := enum_name(cast(Keyword)i);
        array_add(&keywords, to_lower(name));
    }

    return keywords;
}

pub fn main() -> i8 {
    list := keyword_list();
    println("{}", list);
    return 0;
}

#import "Core";
#import "Array";
#import "String";
#import "Prelude";
