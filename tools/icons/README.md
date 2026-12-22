# maze icon

Icon by [Lorc](https://lorcblog.blogspot.com/) under [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)

See <https://game-icons.net/1x1/lorc/maze.html>

`maze.svg` is the source. The other icon files are generated from it.

| File                             | Used by                       |
|----------------------------------|-------------------------------|
| `docs/docs/static/icon/maze.svg` | docs logo                     |
| `docs/docs/static/icon/maze.ico` | docs favicon                  |
| `game/bundle/icons/maze.ico`     | Windows executable and window |

## Regenerate the icons

Install [svico](https://docs.rs/crate/svico/latest) with cargo, which comes
with [Rust](https://rustup.rs/).

```text
cargo install svico
```

After changing `maze.svg`, run the script from PowerShell at the repository
root.

```text
./tools/icons/make_icons.ps1
```

It creates `maze.ico`, which holds the 16, 32, 128 and 256 pixel sizes, copies
it to the game and the docs, and copies `maze.svg` to the docs.
