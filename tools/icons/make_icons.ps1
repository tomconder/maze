# Creates maze.ico from maze.svg and copies it to the game and the docs.
# Copies maze.svg to the docs for the logo.
# Needs svico: cargo install svico

$ErrorActionPreference = 'Stop'

$sizes = '16,32,128,256'
$root = Join-Path $PSScriptRoot '../..'
$svg = Join-Path $PSScriptRoot 'maze.svg'
$ico = Join-Path $PSScriptRoot 'maze.ico'
$docsIcons = Join-Path $root 'docs/docs/static/icon'
$icoDestinations = @(
    (Join-Path $root 'game/bundle/icons'),
    $docsIcons
)

svico $svg -s $sizes -o $ico
if ($LASTEXITCODE -ne 0) {
    throw "svico failed with exit code $LASTEXITCODE"
}

foreach ($destination in $icoDestinations) {
    Copy-Item -Path $ico -Destination $destination
}

Copy-Item -Path $svg -Destination $docsIcons

Remove-Item -Path $ico
