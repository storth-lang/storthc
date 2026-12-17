# IR mangled name not found

- STATUS: OPEN
- PRIORITY: 100
- TAGS: ir

struct element {
    name: string;
    text: string;
    attb: Table(string,string);
    kids: *element;
    script: string;
}

// TODO: IR can not find namemangeled.
pub fn render(dad: *$T{name: string, text: string,
    attb: Table(string,string), kids: *element, script: string},
    rec:=1) -> string{

    sb: String_Builder;
    sb.format("<{} ",dad.name);
    for key,val: dad.attb {
        sb.format("{}=\"{}\" ",key,val);
    }
    sb.format(">");

    sb.format("{}", dad.text);

    while(dad.kids!=null && rec<=1024){
        render(dad.kids,rec=rec+1);
    }

    sb.format("<{}/>", dad.name);
    return sb.to_string();
}

pub fn main() -> i32 {
    html: element = {name = "html"};
    stream := render(&html);
    fs.write("index.html", stream);
    return 0;
}

#import "Prelude";
#import "String";
#import "Io";
#import "Hash_Table";
