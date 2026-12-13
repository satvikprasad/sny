# sny

A static site generator for linked Markdown notes, written in C++20. It parses a directory of notes with [md4c](https://github.com/mity/md4c), resolves the links between them into a graph, and emits one HTML page per note.

The HTML for each Markdown node is defined in `templates/tmpl.sny`, which is compiled into the binary at build time. Links that do not resolve to a note are reported as errors.

## Build

```sh
cmake -S . -B build
cmake --build build --target sny
```

## Usage

```sh
build/sny notes -o static
```

The output directory defaults to `./static/`. During writing, `scripts/sny_watch` rebuilds the site whenever a note, template, or source file changes.
