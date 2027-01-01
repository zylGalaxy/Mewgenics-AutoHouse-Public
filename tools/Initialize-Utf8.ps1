# Dot-source this file so native commands and terminal output use UTF-8,
# including under Windows PowerShell 5.1 with -NoProfile.
$utf8 = [System.Text.UTF8Encoding]::new($false)
[Console]::InputEncoding = $utf8
[Console]::OutputEncoding = $utf8
$OutputEncoding = $utf8
$env:PYTHONIOENCODING = 'utf-8'
