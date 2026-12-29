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

## Snippets

```md
{{github.com/owner/repo/path/to/file @ "ref:first-last"}}
```

embeds lines `first` to `last` of a file in a public GitHub repository, as it was at the git ref, under a link to those lines. `"ref:n"` is a single line and `"ref"` alone is the whole file. A file fetched at a commit hash is cached under `$XDG_CACHE_HOME/sny` (or `~/.cache/sny`); a branch or tag is fetched on every build. A snippet that cannot be fetched, or whose lines are out of range, is reported as an error.
