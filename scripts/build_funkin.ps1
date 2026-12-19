param(
    [switch]$Clean,
    [switch]$Release,
    [string]$Category = "gde",
    [switch]$Gnm
)

$ErrorActionPreference = "Stop"
if ($Gnm) { $Category = "gd" }

$Root    = "S:\KSOFCC\FridayNative"
$OO      = "S:\OpenOrbis\PS4Toolchain"
$Tools   = "$OO\bin\windows"
$Lime    = "$Root\third_party\lime"
$Hxcpp   = "$Root\third_party\hxcpp"
$OpenFL  = "$Root\third_party\openfl"
$Funkin  = "$Root\third_party\funkin"
$Repo    = "$Funkin\.haxelib"
$Ps4Haxe = "$Root\ps4\haxe"
$Out     = "$Root\build"
$Cpp     = if ($Release) { "$Out\funkin_cpp_release" } else { "$Out\funkin_cpp" }
$Stage   = "$Out\pkg_funkin"
$LogOut  = "$Out\build_funkin.log"
$Errors  = "$Out\build_funkin_errors.txt"
$Hxml    = "$Out\funkin.hxml"
$Main    = "ApplicationMain"

$Title     = "Funkin' Native"
$Version   = "1.01"
$TitleId   = "FNKN00001"
$ContentId = "IV0000-FNKN00001_00-FUNKINNATIVE0000"

$Libraries = @("flixel", "flixel-addons", "flixel-animate", "polymod", "json2object", "jsonpath", "jsonpatch",
               "thx.core", "thx.semver", "funkin.vis", "grig.audio", "FlxPartialSound")
$NotFromRepo = @("lime", "openfl", "hxcpp", "hxcpp-debug-server", "haxeui-core", "haxeui-flixel", "hxvlc", "hxdiscord_rpc", "newgrounds")

$FlagsOn = @(
    "HARDCODED_CREDITS", "UNLOCK_EVERYTHING", "PRELOAD_ALL", "FORCE_BLEND_SHADER",
    "FEATURE_FUNKVIS", "FEATURE_LOG_TRACE", "FEATURE_NAUGHTYNESS", "FEATURE_PARTIAL_SOUNDS", "FEATURE_POLYMOD_MODS",
    "FEATURE_LAG_ADJUSTMENT", "FEATURE_DEBUG_DISPLAY", "FEATURE_DEBUG_FILE_LOGGING", "FEATURE_VIDEO_PLAYBACK"
)
if ($Release) {
    $debugOnly = @("FEATURE_DEBUG_FILE_LOGGING")
    $FlagsOn = @($FlagsOn | Where-Object { $debugOnly -notcontains $_ })
}
$FlagsOff = @(
    "GITHUB_BUILD", "EXCLUDE_ARMV7", "EMBED_ASSETS", "REDIRECT_ASSETS_FOLDER", "TESTING_ADS", "CENSOR_EXPLETIVES",
    "FEATURE_COMPRESSED_TEXTURES", "FEATURE_DEBUG_FUNCTIONS", "FEATURE_RESULTS_DEBUG", "FEATURE_DEBUG_TRACY",
    "FEATURE_DISCORD_RPC", "FEATURE_LOST_FOCUS_VOLUME", "FEATURE_FILE_DROP", "FEATURE_GHOST_TAPPING", "FEATURE_HAPTICS",
    "FEATURE_MOBILE_ADVERTISEMENTS", "FEATURE_MOBILE_IAP", "FEATURE_MOBILE_IAR",
    "FEATURE_MOBILE_WEBVIEW", "FEATURE_MOBILE_AGESIGNALS", "FEATURE_NEWGROUNDS", "FEATURE_NEWGROUNDS_AUTOLOGIN",
    "FEATURE_NEWGROUNDS_DEBUG", "FEATURE_NEWGROUNDS_EVENTS", "FEATURE_NEWGROUNDS_TESTING_MEDALS", "FEATURE_OPEN_URL",
    "FEATURE_SCREENSHOTS", "FEATURE_HAXEUI", "FEATURE_DEBUG_MENU", "FEATURE_ANIMATION_EDITOR", "FEATURE_CHART_EDITOR",
    "FEATURE_STAGE_EDITOR", "FEATURE_TOUCH_CONTROLS", "FEATURE_TOUCH_HERE_TO_PLAY", "FEATURE_VIDEO_SUBTITLES"
)

New-Item -ItemType Directory -Force -Path $Out | Out-Null
"" | Out-File -FilePath $LogOut -Encoding utf8
"" | Out-File -FilePath $Errors -Encoding utf8

function Step($text) {
    Write-Host $text -ForegroundColor Cyan
    $text | Out-File -FilePath $LogOut -Append -Encoding utf8
}

function Note($text) {
    Write-Host "      $text" -ForegroundColor DarkGray
    "      $text" | Out-File -FilePath $LogOut -Append -Encoding utf8
}

function Run($exe, $arguments) {
    $previous = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $output = New-Object System.Collections.Generic.List[string]
    $writer = New-Object System.IO.StreamWriter($LogOut, $true, (New-Object System.Text.UTF8Encoding($false)))
    $writer.AutoFlush = $true
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    try {
        & $exe @arguments 2>&1 | ForEach-Object {
            $line = ("$_" -replace '\x1b\[[0-9;]*m', '')
            $output.Add($line)
            $stamp = "[{0:mm\:ss}]" -f $clock.Elapsed
            $writer.WriteLine("$stamp $line")
            $color = if ($line -match 'error:|Error:|undefined symbol|undefined reference') { "Red" } elseif ($line -match 'warning:|Warning:') { "Yellow" } else { "Gray" }
            Write-Host "      $stamp $line" -ForegroundColor $color
        }
        $code = $LASTEXITCODE
    }
    finally {
        $writer.Dispose()
        $ErrorActionPreference = $previous
    }
    if ($code -ne 0) {
        $clean = $output | ForEach-Object { $_ -replace '\x1b\[[0-9;]*m', '' }
        $lines = @($clean | Where-Object {
            $_ -notmatch '^\s*- \[' -and
            $_ -match 'error:|Error:|: characters \d+|: lines \d+|undefined symbol|undefined reference|muito longa|too long|is not recognized'
        } | Select-Object -Unique)
        if ($lines.Count -eq 0) { $lines = @($clean | Select-Object -Last 20) }
        $lines | Out-File -FilePath $Errors -Encoding utf8
        Write-Host ""
        Write-Host ("Failed: {0} (exit code {1}), {2} distinct error lines" -f (Split-Path $exe -Leaf), $code, $lines.Count) -ForegroundColor Yellow
        $lines | Select-Object -First 30 | ForEach-Object { Write-Host $_ }
        Write-Host "Log:    $LogOut"
        Write-Host "Errors: $Errors"
        throw "Build stopped"
    }
}

function Slash([string]$path) { return ($path -replace '\\', '/') }

$Defined = @("cpp", "native", "sys", "orbis", "console", "static_link", "openfl", "lime", "lime-openal", "lime-cffi", "lime-opengl", "HXCPP_M64", "toolchain")

function Test-Condition([string]$expression) {
    foreach ($alternative in ($expression -split '\|\|')) {
        $all = $true
        foreach ($part in ($alternative -split '&&')) {
            $term = $part.Trim().Trim('(', ')').Trim()
            if (-not $term) { continue }
            $negate = $term.StartsWith("!")
            $name = $term.TrimStart("!").Trim()
            $value = $Defined -contains $name
            if ($negate) { $value = -not $value }
            if (-not $value) { $all = $false; break }
        }
        if ($all) { return $true }
    }
    return $false
}

function Test-Attributes([string]$attributes) {
    if ($attributes -match '\bif\s*=\s*"([^"]*)"' -and -not (Test-Condition $Matches[1])) { return $false }
    if ($attributes -match '\bunless\s*=\s*"([^"]*)"' -and (Test-Condition $Matches[1])) { return $false }
    return $true
}

function IncludeFlags([string]$library) {
    $include = Join-Path $library "include.xml"
    if (-not (Test-Path -LiteralPath $include)) { return @() }
    $text = Get-Content -LiteralPath $include -Raw
    $text = [regex]::Replace($text, '<!--.*?-->', '', 'Singleline')
    $sectionRegex = New-Object System.Text.RegularExpressions.Regex('<section\b([^>]*)>((?:(?!<section\b).)*?)</section>', 'Singleline')
    while ($sectionRegex.IsMatch($text)) {
        $text = $sectionRegex.Replace($text, [System.Text.RegularExpressions.MatchEvaluator] {
            param($m)
            if (Test-Attributes $m.Groups[1].Value) { $m.Groups[2].Value } else { "" }
        })
    }
    $flags = @()
    foreach ($match in [regex]::Matches($text, '<haxeflag\b([^>]*?)/?>')) {
        $attributes = $match.Groups[1].Value
        if (-not (Test-Attributes $attributes)) { continue }
        $name = if ($attributes -match '\bname\s*=\s*"([^"]*)"') { $Matches[1] } else { "" }
        $value = if ($attributes -match '\bvalue\s*=\s*"([^"]*)"') { $Matches[1] } else { "" }
        if (-not $name) { continue }
        $flags += $(if ($value) { "$name $value" } else { $name })
    }
    foreach ($match in [regex]::Matches($text, '<haxedef\b([^>]*?)/?>')) {
        $attributes = $match.Groups[1].Value
        if (-not (Test-Attributes $attributes)) { continue }
        $name = if ($attributes -match '\bname\s*=\s*"([^"]*)"') { $Matches[1] } else { "" }
        $value = if ($attributes -match '\bvalue\s*=\s*"([^"]*)"') { $Matches[1] } else { "" }
        if (-not $name) { continue }
        $flags += $(if ($value) { "-D $name=$value" } else { "-D $name" })
    }
    return $flags
}

$HmmDirs = @{}
foreach ($dep in (Get-Content -LiteralPath "$Funkin\hmm.json" -Raw | ConvertFrom-Json).dependencies) {
    if ($dep.dir) { $HmmDirs[$dep.name] = $dep.dir }
}

function ResolveLibrary([string]$name) {
    $folder = "$Repo\" + ($name -replace '\.', ',')
    if (-not (Test-Path -LiteralPath $folder)) { return $null }
    $path = $null
    if (Test-Path -LiteralPath "$folder\.dev") {
        $path = (Get-Content -LiteralPath "$folder\.dev" -Raw).Trim()
    } elseif (Test-Path -LiteralPath "$folder\.current") {
        $current = (Get-Content -LiteralPath "$folder\.current" -Raw).Trim()
        $path = Join-Path $folder ($current -replace '\.', ',')
    }
    if (-not $path -or -not (Test-Path -LiteralPath $path)) { return $null }
    if ($HmmDirs.ContainsKey($name) -and (Test-Path -LiteralPath (Join-Path $path "$($HmmDirs[$name])\haxelib.json"))) {
        $path = Join-Path $path $HmmDirs[$name]
    }
    $info = $null
    if (Test-Path -LiteralPath "$path\haxelib.json") { $info = Get-Content -LiteralPath "$path\haxelib.json" -Raw | ConvertFrom-Json }
    $classPath = $path
    if ($info -and $info.classPath) { $classPath = Join-Path $path $info.classPath }
    $deps = @()
    if ($info -and $info.dependencies) { $deps = @($info.dependencies.PSObject.Properties | ForEach-Object { $_.Name }) }
    return @{ Name = $name; Path = $path; ClassPath = $classPath; Version = $(if ($info) { $info.version } else { "0.0.0" }); Dependencies = $deps }
}

Step "[1/6] Checking prerequisites"
$lib = "$Lime\ndll\Orbis\liblime.a"
if (-not (Test-Path -LiteralPath $lib)) { throw "Missing $lib. Run scripts\build_lime_native.ps1 first." }
$checks = @(
    @("$Lime\project\Build.xml", "orbis:openal"),
    @("$Lime\project\Build.xml", "orbis:audio"),
    @("$Lime\project\src\backend\orbis\OrbisApplication.cpp", "orbis:openal-prims-call"),
    @("$Lime\src\lime\system\CFFI.hx", "orbis:cffi-static"),
    @("$Hxcpp\toolchain\orbis-toolchain.xml", "orbis:static-prims"),
    @("$Hxcpp\toolchain\orbis-toolchain.xml", "orbis:audioout-lib"),
    @("$Lime\project\src\bindings\opengl\OpenGLBindings.cpp", "orbis:program-status"),
    @("$Lime\src\lime\system\System.hx", "orbis:display"),
    @("$Funkin\source\funkin\modding\PolymodHandler.hx", "orbis:mods"),
    @("$Funkin\source\funkin\util\logging\CrashHandler.hx", "orbis:logs"),
    @("$OpenFL\src\openfl\display\BitmapData.hx", "orbis:texture-dispose"),
    @("$Lime\project\src\bindings\opengl\OpenGLBindings.cpp", "orbis:texture-image"),
    @("$Lime\project\src\bindings\opengl\OpenGLBindings.cpp", "orbis:use-program"),
    @("$Lime\project\src\bindings\opengl\OpenGLBindings.cpp", "orbis:texture-clear"),
    @("$Lime\project\src\bindings\opengl\OpenGLBindings.cpp", "orbis:texture-retry"),
    @("$Lime\project\Build.xml", "orbis:video"),
    @("$Ps4Haxe\hxvlc\openfl\Video.hx", "orbis_video_open"),
    @("$Lime\project\src\backend\orbis\OrbisGpu.cpp", "GpuTexturesReport")
)
foreach ($check in $checks) {
    if (-not ([System.IO.File]::ReadAllText($check[0]).Contains($check[1]))) {
        throw "$($check[0]) is missing patch $($check[1]). Run scripts\setup\patch_lime_orbis.ps1 and scripts\setup\patch_funkin_orbis.ps1 first."
    }
}
$libTime = (Get-Item -LiteralPath $lib).LastWriteTime
$newer = @(Get-ChildItem -LiteralPath "$Lime\project\src\backend\orbis" -File | Where-Object { $_.LastWriteTime -gt $libTime } | ForEach-Object { $_.Name })
if ($newer.Count -gt 0) { throw ("liblime.a is older than: " + ($newer -join ", ") + ". Run scripts\build_lime_native.ps1 first.") }
foreach ($file in @("$Ps4Haxe\ApplicationMain.hx", "$Ps4Haxe\ManifestResources.hx", "$Root\tests\lime\CrashLog.hx", "$Funkin\source\Main.hx", "$Funkin\hmm.json")) {
    if (-not (Test-Path -LiteralPath $file)) { throw "Missing $file" }
}

$resolved = [ordered]@{}
$queue = New-Object System.Collections.Queue
foreach ($name in $Libraries) { $queue.Enqueue($name) }
$missing = @()
while ($queue.Count -gt 0) {
    $name = $queue.Dequeue()
    if ($resolved.Contains($name) -or $NotFromRepo -contains $name) { continue }
    $entry = ResolveLibrary $name
    if (-not $entry) { $missing += $name; continue }
    $resolved[$name] = $entry
    foreach ($dep in $entry.Dependencies) { $queue.Enqueue($dep) }
}
if ($missing.Count -gt 0) { throw ("Libraries missing in ${Repo}: " + ($missing -join ", ") + ". Run scripts\setup\install_funkin_libs.ps1.") }
foreach ($entry in $resolved.Values) { Note ("{0,-16} {1,-10} {2}" -f $entry.Name, $entry.Version, $entry.ClassPath.Substring($Root.Length + 1)) }

Step "[2/6] Writing funkin.hxml"
$limeVersion = (Get-Content -LiteralPath "$Lime\haxelib.json" -Raw | ConvertFrom-Json).version
$openflVersion = (Get-Content -LiteralPath "$OpenFL\haxelib.json" -Raw | ConvertFrom-Json).version
$lines = @()
$lines += ("-cp " + (Slash $Ps4Haxe))
$lines += ("-cp " + (Slash "$Root\tests\lime"))
$lines += ("-cp " + (Slash "$Funkin\source"))
$lines += ("-cp " + (Slash "$Lime\src"))
$lines += "-D lime=$limeVersion"
$lines += "-D tools=$limeVersion"
foreach ($define in @("lime-funkin", "native", "desktop", "lime-opengl", "lime-openal", "lime-cairo", "lime-harfbuzz", "lime-cffi")) {
    $lines += "-D $define"
}
# video playback: ps4\haxe\hxvlc is a small stand-in for the hxvlc library, backed by the system AvPlayer (OrbisVideo.cpp)
$lines += "-D hxvlc=1.0.0-orbis"
$lines += ("-cp " + (Slash "$OpenFL\src"))
$lines += "-D openfl=$openflVersion"
foreach ($entry in $resolved.Values) {
    $lines += "-cp " + (Slash $entry.ClassPath)
    $lines += "-D $($entry.Name)=$($entry.Version)"
}
# ps4\haxe_override replaces library classes: Haxe searches the last -cp first, so this folder wins
$lines += ("-cp " + (Slash "$Root\ps4\haxe_override"))
$lines += "--macro lime._internal.macros.DefineMacro.run()"
$lines += "--macro haxe.macro.Compiler.addMetadata(""@:autoBuild(lime._internal.macros.AssetsMacro.embedBytes())"", ""haxe.io.Bytes"")"
$openflFlags = @(IncludeFlags $OpenFL)
if (-not ($openflFlags -match 'flash:openfl')) { $openflFlags += "--remap flash:openfl" }
if (-not (Test-Path -LiteralPath "$OpenFL\src\openfl\utils\_internal\ExtraParamsMacro.hx")) {
    $openflFlags = @($openflFlags | Where-Object { $_ -notmatch 'ExtraParamsMacro' })
    $openflFlags += "--macro allowPackage('flash')"
}
$lines += $openflFlags
Note ("openfl include.xml: " + ($openflFlags -join " | "))
if (Test-Path -LiteralPath "$OpenFL\extraParams.hxml") {
    $lines += @(Get-Content -LiteralPath "$OpenFL\extraParams.hxml" | ForEach-Object { $_.Trim() } | Where-Object { $_ -and -not $_.StartsWith("#") })
}
foreach ($entry in $resolved.Values) {
    $libraryFlags = @(IncludeFlags $entry.Path)
    $lines += $libraryFlags
    if ($libraryFlags.Count -gt 0) { Note ("{0} include.xml: {1}" -f $entry.Name, ($libraryFlags -join " | ")) }
    $extra = Join-Path $entry.Path "extraParams.hxml"
    if (Test-Path -LiteralPath $extra) {
        $lines += @(Get-Content -LiteralPath $extra | ForEach-Object { $_.Trim() } | Where-Object { $_ -and -not $_.StartsWith("#") })
    }
}
# create-fself needs the ELF symbol table: without HXCPP_DEBUG_LINK the toolchain strips it ("no symbol section")
$lines += "-D HXCPP_DEBUG_LINK"
# null checks and Haxe line numbers in crash reports, in development and release alike (same behaviour in both)
$lines += @("-D HXCPP_CHECK_POINTER", "-D HXCPP_STACK_LINE", "-D HXCPP_STACK_TRACE")
foreach ($flag in $FlagsOn) { $lines += "-D $flag" }
foreach ($flag in $FlagsOff) { $lines += "-D NO_$flag" }
if ($Release) {
    foreach ($flag in $debugOnly) { $lines += "-D NO_$flag" }
    $lines += "-D funkin_native_release"
}
$lines += @(
    "-D funkin=0.8.7",
    "-D openfl-enable-handle-error",
    "-D lime_disable_assets_version",
    "-D hscriptPos",
    "-D FLX_NO_DEBUG",
    "-D analyzer-optimize",
    "-D FLX_NO_FOCUS_LOST_SCREEN",
    "-D NAPE_RELEASE_BUILD",
    "-D POLYMOD_SCRIPT_EXT=.hscript",
    "-D POLYMOD_SCRIPT_LIBRARY=scripts",
    "-D POLYMOD_ROOT_PATH=scripts/",
    "-D POLYMOD_APPEND_FOLDER=_append",
    "-D POLYMOD_MERGE_FOLDER=_merge",
    "-D POLYMOD_MOD_METADATA_FILE=_polymod_meta.json",
    "-D POLYMOD_MOD_ICON_FILE=_polymod_icon.png",
    "-dce no",
    "--macro include('funkin', true, ['funkin.mobile.*', 'funkin.ui.debug.anim.*', 'funkin.ui.debug.charting.*', 'funkin.ui.debug.stage.*', 'funkin.ui.debug.stageeditor.*', 'funkin.ui.haxeui.*'])",
    "--macro include('animate')",
    "--macro include('openfl')",
    "--macro include('lime', true, ['lime.tools.*', 'lime._internal.*'])",
    "--macro include('flixel', true, ['flixel.addons.editors.spine.*', 'flixel.addons.nape.*', 'flixel.system.macros.*', 'flixel.addons.tile.FlxRayCastTilemap'])",
    "--macro addMetadata('@:build(funkin.util.macro.FlxMacro.buildFlxBasic())', 'flixel.FlxBasic')",
    "--macro addMetadata('@:build(funkin.util.macro.FlxMacro.buildFlxSprite())', 'flixel.FlxSprite')",
    "-main $Main",
    "-D orbis",
    "-D toolchain=orbis"
)
if ($Gnm) { $lines += "-D orbis_gnm" }
$lines += ("-cpp " + (Slash $Cpp))
$joined = @($lines | Where-Object { $_ -match '^(-cp|-cpp|-D) .* (-cp|-cpp|-D|-main) ' })
if ($joined.Count -gt 0) { throw ("funkin.hxml has merged lines: " + ($joined -join " || ")) }
$lines | Out-File -FilePath $Hxml -Encoding ascii
Note ("{0} lines, {1} libraries, {2} flags on, {3} flags off" -f $lines.Count, $resolved.Count, $FlagsOn.Count, $FlagsOff.Count)

Step "[3/6] Compiling Haxe -> C++ -> $Main.elf (the first build takes a long time)"
$stampFile = "$Cpp\toolchain.sha256"
$toolchainHash = (Get-FileHash -Algorithm SHA256 -LiteralPath "$Hxcpp\toolchain\orbis-toolchain.xml").Hash
$previousHash = if (Test-Path -LiteralPath $stampFile) { (Get-Content -LiteralPath $stampFile -Raw).Trim() } else { "" }
if (($Clean -or $previousHash -ne $toolchainHash) -and (Test-Path -LiteralPath "$Cpp\obj")) {
    Note "clearing the object cache"
    Remove-Item -Recurse -Force -LiteralPath "$Cpp\obj"
}
$Elf = "$Cpp\$Main.elf"
if (Test-Path -LiteralPath $Elf) { Remove-Item -Force -LiteralPath $Elf }
$start = Get-Date
$env:HXCPP_COMPILE_THREADS = [Environment]::ProcessorCount
Note ("compiling with {0} threads; compiler output follows" -f $env:HXCPP_COMPILE_THREADS)
Set-Location $Funkin
Run "haxe" @($Hxml)
Set-Location $Root
if (-not (Test-Path -LiteralPath $Elf)) { throw "$Main.elf was not produced in $Cpp" }
Set-Content -LiteralPath $stampFile -Value $toolchainHash -Encoding ascii
Note ("$Main.elf {0:N1} MB in {1:N1} min" -f ((Get-Item -LiteralPath $Elf).Length / 1MB), ((Get-Date) - $start).TotalMinutes)

Step "[4/6] Preparing package folder and eboot.bin"
if (Test-Path -LiteralPath $Stage) { Remove-Item -Recurse -Force -LiteralPath $Stage }
New-Item -ItemType Directory -Force -Path $Stage | Out-Null
Copy-Item -Recurse "$Root\assets\sce_sys" "$Stage\sce_sys"
Copy-Item -Recurse "$Root\assets\sce_module" "$Stage\sce_module"
$extraFiles = @()
$GeneratedCache = "$Root\build\shaders\cache.bin"
$OrbisGlCache = "$Root\third_party\graphics\OrbisGL\OrbisGL\Shaders\Shaders.bin"
$cacheSource = if (Test-Path -LiteralPath $GeneratedCache) { $GeneratedCache } elseif (Test-Path -LiteralPath $OrbisGlCache) { $OrbisGlCache } else { $null }
if ($cacheSource) {
    New-Item -ItemType Directory -Force -Path "$Stage\shaders" | Out-Null
    Copy-Item -LiteralPath $cacheSource -Destination "$Stage\shaders\cache.bin"
    $extraFiles += "shaders/cache.bin"
    Note ("shader cache from " + $cacheSource.Substring($Root.Length + 1))
}
# L3 + R3 menu: controller button icons, read from /app0/ui
$uiIcons = @("button_X.png", "button_C.png", "button_T.png", "button_S.png", "L1.png", "R1.png")
$uiMissing = @()
foreach ($icon in $uiIcons) {
    $source = Join-Path "$Root\assets" $icon
    if (-not (Test-Path -LiteralPath $source)) { $uiMissing += $icon; continue }
    New-Item -ItemType Directory -Force -Path "$Stage\ui" | Out-Null
    Copy-Item -LiteralPath $source -Destination "$Stage\ui\$icon"
    $extraFiles += "ui/$icon"
}
if ($uiMissing.Count -gt 0) { Note ("menu icons missing, the menu shows text instead: " + ($uiMissing -join ", ")) }
else { Note "menu icons: $($uiIcons.Count) files in ui/" }
Set-Location $Stage
Run "$Tools\create-fself.exe" @("-in=$Elf", "-out=$Stage\$Main.oelf", "--eboot", "eboot.bin", "--paid", "0x3800000000000011")
if (-not (Test-Path -LiteralPath "$Stage\eboot.bin")) { throw "eboot.bin was not produced" }

Step "[5/6] Creating param.sfo and pkg.gp4"
$Sfo = "sce_sys\param.sfo"
$Pkg = "$Tools\PkgTool.Core.exe"
Run $Pkg @("sfo_new", $Sfo)
Run $Pkg @("sfo_setentry", $Sfo, "APP_TYPE", "--type", "Integer", "--maxsize", "4", "--value", "1")
Run $Pkg @("sfo_setentry", $Sfo, "APP_VER", "--type", "Utf8", "--maxsize", "8", "--value", $Version)
Run $Pkg @("sfo_setentry", $Sfo, "ATTRIBUTE", "--type", "Integer", "--maxsize", "4", "--value", "0")
Run $Pkg @("sfo_setentry", $Sfo, "CATEGORY", "--type", "Utf8", "--maxsize", "4", "--value", $Category)
Run $Pkg @("sfo_setentry", $Sfo, "CONTENT_ID", "--type", "Utf8", "--maxsize", "48", "--value", $ContentId)
Run $Pkg @("sfo_setentry", $Sfo, "DOWNLOAD_DATA_SIZE", "--type", "Integer", "--maxsize", "4", "--value", "0")
Run $Pkg @("sfo_setentry", $Sfo, "SYSTEM_VER", "--type", "Integer", "--maxsize", "4", "--value", "0")
Run $Pkg @("sfo_setentry", $Sfo, "TITLE", "--type", "Utf8", "--maxsize", "128", "--value", $Title)
Run $Pkg @("sfo_setentry", $Sfo, "TITLE_ID", "--type", "Utf8", "--maxsize", "12", "--value", $TitleId)
Run $Pkg @("sfo_setentry", $Sfo, "VERSION", "--type", "Utf8", "--maxsize", "8", "--value", $Version)

$files = @("eboot.bin", "sce_sys/param.sfo")
if (Test-Path "sce_sys\icon0.png") { $files += "sce_sys/icon0.png" }
if (Test-Path "sce_sys\about\right.sprx") { $files += "sce_sys/about/right.sprx" }
Get-ChildItem "sce_module" -File | ForEach-Object { $files += "sce_module/$($_.Name)" }
$files += $extraFiles
Run "$Tools\create-gp4.exe" @("-out", "pkg.gp4", "--content-id=$ContentId", "--files", ($files -join " "))

$gp4Path = Join-Path $Stage "pkg.gp4"
[xml]$gp4 = Get-Content -LiteralPath $gp4Path -Raw
$rootdir = $gp4.GetElementsByTagName("rootdir") | Select-Object -First 1
if (-not $rootdir) { throw "pkg.gp4 has no rootdir element" }
foreach ($file in $files) {
    $parts = $file -split "/"
    $parent = $rootdir
    for ($i = 0; $i -lt $parts.Length - 1; $i++) {
        $existing = $null
        foreach ($child in $parent.ChildNodes) {
            if ($child.Name -eq "dir" -and $child.GetAttribute("targ_name") -eq $parts[$i]) { $existing = $child; break }
        }
        if (-not $existing) {
            $existing = $gp4.CreateElement("dir", $rootdir.NamespaceURI)
            $existing.SetAttribute("targ_name", $parts[$i])
            [void]$parent.AppendChild($existing)
        }
        $parent = $existing
    }
}
$gp4.Save($gp4Path)

Step "[6/6] Building PKG"
Run $Pkg @("pkg_build", "pkg.gp4", ".")
$pkgFile = Get-ChildItem $Stage -Filter *.pkg | Select-Object -First 1
if (-not $pkgFile) { throw "PKG not found in $Stage" }
Move-Item -Force $pkgFile.FullName "$Out\$($pkgFile.Name)"

Set-Location $Root
Write-Host ""
Write-Host "OK: $Out\$($pkgFile.Name)" -ForegroundColor Green
Write-Host "Assets are read from /data/FridayNative/assets on the PS4." -ForegroundColor Green
Write-Host "Log: $LogOut"
