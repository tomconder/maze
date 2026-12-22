# maze icon

Icon by [Lorc](https://lorcblog.blogspot.com/) under [CC BY 3.0](http://creativecommons.org/licenses/by/3.0/)

See <https://game-icons.net/1x1/lorc/maze.html>

## Creating Icon for Windows

Use cups to install `ImageMagick`

```text
choco install imagemagick
```

Run these from `tools/icons` to regenerate the png files from `maze.svg`

```text
magick -background none maze.svg -resize 16x16 icon-16.png
magick -background none maze.svg -resize 32x32 icon-32.png
magick -background none maze.svg -resize 128x128 icon-128.png
magick -background none maze.svg -resize 256x256 icon-256.png
magick -background none maze.svg -resize 512x512 maze.png
```

Use magick to create a ico file

```text
"c:\Program Files\ImageMagick-7.1.0-Q16-HDRI\magick.exe" icon-16.png icon-32.png icon-128.png icon-256.png maze.ico
```

## Optimize Icon

Use oxipng to optimize png files by stripping metadata and reducing color depth.

```text
oxipng --zopfli -o max --strip safe --scale16 .\*.png
```
