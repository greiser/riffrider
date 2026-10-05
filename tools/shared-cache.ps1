# Prints the shared per-user data folder (stems/, models/) that dev scripts link into their private
# caches: %LOCALAPPDATA%\RiffRider, or, until the app has run once since the rename (its first run moves
# the folder), the folder of the app's old name.
#   $shared = & (Join-Path <repo> 'tools\shared-cache.ps1')
$new = Join-Path $env:LOCALAPPDATA 'RiffRider'
if (Test-Path $new) { return $new }
$old = Join-Path $env:LOCALAPPDATA 'RiffMaster'   # names-check: legacy (pre-rename folder, not moved yet)
if (Test-Path $old) { return $old }
return $new
