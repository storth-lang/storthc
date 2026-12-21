# @Bug index into a dynamic array fails at lowering which is weird

- STATUS: OPEN
- PRIORITY: 100
- TAGS: ir

if I do
```rs
buf: [..]char
buf[0] fails
```