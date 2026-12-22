# maze icon

Icon by [Lorc](https://lorcblog.blogspot.com/) under [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/)

See <https://game-icons.net/1x1/lorc/maze.html>

`maze.svg` is the source. The other icon files are generated from it.

| File                             | Used by                       |
|----------------------------------|-------------------------------|
| `tools/icons/maze.png`           | master copy of the docs logo  |
| `docs/docs/static/icon/maze.png` | docs logo                     |
| `docs/docs/static/icon/maze.ico` | docs favicon                  |
| `game/bundle/icons/maze.ico`     | Windows executable and window |

## Install the tools

The tools install with cargo, which comes with [Rust](https://rustup.rs/).

```text
cargo install resvg svico oxipng
```

## Regenerate the icons

Run these from `tools/icons`.

1. Render the png and optimize it

   ```text
   resvg --width 512 --height 512 maze.svg maze.png
   oxipng --zopfli -o max --strip safe --scale16 maze.png
   ```

2. Create the ico, which holds the 16, 32, 128 and 256 pixel sizes

   ```text
   svico maze.svg -s 16,32,128,256
   ```

3. Copy `maze.png` to `docs/docs/static/icon`. Copy `maze.ico` to
   `docs/docs/static/icon` and `game/bundle/icons`, then delete
   `tools/icons/maze.ico`
