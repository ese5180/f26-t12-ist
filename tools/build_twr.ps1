# Build the dwm1001_twr role images (hub, anchor, tag) with sysbuild and copy
# each signed OTA image and its symbol file to dwm1001_twr\dist under a
# labelled name: ist-<role>-v<version>.signed.bin / .elf.
#
# Run through tools\build_twr.cmd. Arguments: the roles to handle (default
# all three). With TWR_COLLECT_ONLY=1 nothing is built; the existing build
# folders dwm1001_twr\build_<role> (for example from VS Code) or
# dwm1001_twr\b_<role> are collected; if a role has both, the newest image wins.
# A build always goes to build_<role>, and that folder is then collected.
#
# Keep the repository path short: Windows limits a path to 259 characters
# and the memfault object files sit deep inside the build folder. With the
# clone at C:\Users\<name>\git\f26-t12-ist the longest one is about 248.

param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$Roles
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$app = Join-Path $root 'dwm1001_twr'
$dist = Join-Path $app 'dist'
$allRoles = @('hub', 'anchor', 'tag')

if (-not $Roles -or $Roles.Count -eq 0) { $Roles = $allRoles }
$Roles = @($Roles | ForEach-Object { $_.ToLowerInvariant() })
foreach ($role in $Roles) {
    if ($allRoles -notcontains $role) {
        Write-Host "build_twr: unknown role '$role'. Use hub, anchor and/or tag."
        exit 2
    }
}

$collectOnly = $env:TWR_COLLECT_ONLY -and ($env:TWR_COLLECT_ONLY -ne '0')

Push-Location $root
try {
    if (-not $collectOnly) {
        foreach ($role in $Roles) {
            $flag = "-DCONFIG_TWR_ROLE_$($role.ToUpperInvariant())=y"
            Write-Host ""
            Write-Host "=== build_twr: building $role (dwm1001_twr\build_$role) ==="
            & (Join-Path $PSScriptRoot 'ncs.cmd') west build -p always -b decawave_dwm1001_dev --sysbuild -d "dwm1001_twr\build_$role" dwm1001_twr -- $flag
            if ($LASTEXITCODE -ne 0) {
                Write-Host "build_twr: the $role build failed (exit $LASTEXITCODE)."
                exit 1
            }
        }
    }

    New-Item -ItemType Directory -Force -Path $dist | Out-Null
    $results = @()
    foreach ($role in $Roles) {
        # After a build, collect what was just built. Otherwise take the newest
        # finished build of the role, from either folder name.
        $folders = @("build_$role")
        if ($collectOnly) { $folders += "b_$role" }
        $finished = @($folders | Where-Object {
            $z = Join-Path $app "$_\dwm1001_twr\zephyr"
            (Test-Path "$z\zephyr.signed.bin") -and (Test-Path "$z\zephyr.elf") -and (Test-Path "$z\.config")
        } | Sort-Object -Descending {
            (Get-Item (Join-Path $app "$_\dwm1001_twr\zephyr\zephyr.signed.bin")).LastWriteTime
        })
        if ($finished.Count -eq 0) {
            Write-Host "build_twr: no finished sysbuild build in dwm1001_twr\$($folders -join ' or dwm1001_twr\')."
            Write-Host "           Build it first (guide Part 3), or run without TWR_COLLECT_ONLY."
            exit 1
        }
        $folder = $finished[0]
        if ($finished.Count -gt 1) {
            Write-Host "build_twr: $role is built in $($finished -join ' and '); using $folder (newest)."
        }
        $zephyr = Join-Path $app "$folder\dwm1001_twr\zephyr"
        $bin = Join-Path $zephyr 'zephyr.signed.bin'
        $elf = Join-Path $zephyr 'zephyr.elf'
        $config = Join-Path $zephyr '.config'

        # The folder must hold exactly the role its name says.
        $roleFlag = "CONFIG_TWR_ROLE_$($role.ToUpperInvariant())=y"
        if (-not (Select-String -Path $config -SimpleMatch $roleFlag -Quiet)) {
            Write-Host "build_twr: dwm1001_twr\$folder was not built as $role ($roleFlag missing)."
            Write-Host "           Delete that folder and build it again with -D$roleFlag."
            exit 1
        }

        # The version the image reports, read from the build itself.
        $header = Get-ChildItem -Path (Join-Path $zephyr 'include\generated') -Recurse -Filter 'app_version.h' -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if (-not $header) {
            Write-Host "build_twr: no app_version.h in dwm1001_twr\$folder; is it a complete build?"
            exit 1
        }
        $m = Select-String -Path $header.FullName -Pattern '#define\s+APP_VERSION_STRING\s+"([^"]+)"'
        if (-not $m) {
            Write-Host "build_twr: APP_VERSION_STRING not found in $($header.FullName)"
            exit 1
        }
        $version = $m.Matches[0].Groups[1].Value
        if ($version -match '-') {
            Write-Host "build_twr: warning: version '$version' carries an EXTRAVERSION suffix;"
            Write-Host "           the nRF Cloud release version must match it exactly."
        }

        $name = "ist-$role-v$version"
        Copy-Item -Force $bin (Join-Path $dist "$name.signed.bin")
        Copy-Item -Force $elf (Join-Path $dist "$name.elf")
        $results += [pscustomobject]@{
            Role    = $role
            Version = $version
            Folder  = "dwm1001_twr\$folder"
            Image   = "dwm1001_twr\dist\$name.signed.bin"
            Symbols = "dwm1001_twr\dist\$name.elf"
            Built   = (Get-Item $bin).LastWriteTime.ToString('yyyy-MM-dd HH:mm')
        }
    }

    Write-Host ""
    Write-Host "build_twr: collected in dwm1001_twr\dist (upload these to nRF Cloud, guide Part 4):"
    $results | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
}
finally {
    Pop-Location
}
