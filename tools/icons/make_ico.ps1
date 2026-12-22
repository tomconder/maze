# Creates maze.ico from maze.svg and copies it to the game and the docs.
# Needs svico: cargo install svico

$ErrorActionPreference = 'Stop'

$sizes = '16,32,128,256'
$root = Join-Path $PSScriptRoot '../..'
$svg = Join-Path $PSScriptRoot 'maze.svg'
$ico = Join-Path $PSScriptRoot 'maze.ico'
$destinations = @(
    'game/bundle/icons',
    'docs/docs/static/icon'
)

svico $svg -s $sizes -o $ico
if ($LASTEXITCODE -ne 0) {
    throw "svico failed with exit code $LASTEXITCODE"
}

foreach ($destination in $destinations) {
    Copy-Item -Path $ico -Destination (Join-Path $root $destination)
}

Remove-Item -Path $ico
