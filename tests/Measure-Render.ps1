# Run from the repository root with an unpackaged RenderBenchmark build.
param(
    [Parameter(Mandatory)][string]$Matrix,
    [Parameter(Mandatory)][string]$Output,
    [string]$Exe = 'out/msi-benchmark/x64/Release/bin/urPDF.exe'
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes,System.Drawing,System.Windows.Forms
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class RenderWindow {
    [StructLayout(LayoutKind.Sequential)] public struct Rect {public int x,y,r,b;}
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out Rect r);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h,IntPtr after,int x,int y,int w,int height,uint flags);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h,IntPtr dc,uint flags);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
}
"@
[void][RenderWindow]::SetThreadDpiAwarenessContext([IntPtr](-4))
$settings = Join-Path $env:LOCALAPPDATA 'urPDF-RenderBenchmark'
[void][IO.Directory]::CreateDirectory($settings)
$exePath = (Resolve-Path $Exe).Path
if (Get-Process urPDF -ErrorAction SilentlyContinue) { throw 'Close existing urPDF instances before measuring.' }

function Get-RenderControl($id) {
    $condition = New-Object Windows.Automation.PropertyCondition([Windows.Automation.AutomationElement]::AutomationIdProperty,$id)
    $element = $root.FindFirst([Windows.Automation.TreeScope]::Descendants,$condition)
    if (!$element) { throw "Missing $id for $($case.id). Check the window width and DPI." }
    $element
}
function Read-RenderSample {
    if (!(Test-Path -LiteralPath $trace -PathType Leaf)) { return }
    # The writer can be partway through a row. Only consume newline-terminated samples.
    $file = [IO.File]::Open($trace,'Open','Read','ReadWrite')
    try {
        $reader = [IO.StreamReader]::new($file)
        $header = $reader.ReadLine()
        if (!$header) { return }
        $file.Position = [Math]::Max(0L,$file.Length-4096)
        $reader.DiscardBufferedData()
        $tail = $reader.ReadToEnd()
        if (!$tail.EndsWith("`n")) { return }
        $fields = ($tail.TrimEnd() -split "`n")[-1] -split ','
        $view = 0
        if ($fields.Count -ge 39 -and $fields.Count -eq ($header -split ',').Count -and
            [int]::TryParse($fields[1],[ref]$view) -and $fields[38] -eq '0') {
            $header,($fields -join ',') | ConvertFrom-Csv
        }
    }
    finally {
        if ($reader) { $reader.Dispose() }
        $file.Dispose()
    }
}
function Wait-RenderIdle([int]$minMs = 50, [int]$afterView = -1) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 15
        if ($process.HasExited) { throw "Early exit $($process.ExitCode)" }
        if ($watch.ElapsedMilliseconds -gt 12000) { throw "Timeout waiting for $trace" }
        if ($watch.ElapsedMilliseconds -lt $minMs) { continue }
        $sample = Read-RenderSample
        if ($sample -and [int]$sample.view -gt $afterView) {
            $script:lastSample = $sample
            return
        }
    } while ($true)
}
function Get-RenderStep([double]$size) {
    if ($size -le 0 -or $size -ge 100) { return 0.0 }
    [Math]::Min(100.0,100*$size/(100-$size))
}
function Set-RenderScroll([double]$x,[double]$y) {
    $state = $sc.Current
    if (!$state.HorizontallyScrollable) { $x = [Windows.Automation.ScrollPattern]::NoScroll }
    if (!$state.VerticallyScrollable) { $y = [Windows.Automation.ScrollPattern]::NoScroll }
    if ($x -ge 0 -or $y -ge 0) { $sc.SetScrollPercent($x,$y) }
}
function Invoke-RenderStep([double]$x,[double]$y) {
    $state = $sc.Current
    $move = ($state.HorizontallyScrollable -and [Math]::Abs($state.HorizontalScrollPercent-$x) -gt 0.00001) -or
            ($state.VerticallyScrollable -and [Math]::Abs($state.VerticalScrollPercent-$y) -gt 0.00001)
    if (!$move) { return }
    $before = [int]$lastSample.view
    Set-RenderScroll $x $y
    Wait-RenderIdle 30 $before
}
function Save-RenderImage($name) {
    $r = New-Object RenderWindow+Rect
    [void][RenderWindow]::GetWindowRect($hw,[ref]$r)
    $image = New-Object Drawing.Bitmap(($r.r-$r.x),($r.b-$r.y))
    $g = [Drawing.Graphics]::FromImage($image)
    $dc = $g.GetHdc()
    try { [void][RenderWindow]::PrintWindow($hw,$dc,2) }
    finally { $g.ReleaseHdc($dc); $g.Dispose() }
    $image.Save((Join-Path $dir "$name.png"),[Drawing.Imaging.ImageFormat]::Png)
    $image.Dispose()
}

$cases = @(Import-Csv -LiteralPath $Matrix)
if (!$cases.Count) { throw 'Empty benchmark matrix' }
$ids = @{}
foreach ($case in $cases) {
    if ($case.id -notmatch '^[a-zA-Z0-9_-]+$' -or $ids.ContainsKey($case.id)) { throw "Invalid or duplicate run name $($case.id)" }
    $ids[$case.id] = $true
    if ($case.mode -notin 'open','route','book','stress','dpi','edge','rotate','zoom','close','shots') { throw "Invalid mode for $($case.id)" }
    if (!(Test-Path -LiteralPath $case.pdf -PathType Leaf)) { throw "Missing PDF for $($case.id)" }
    foreach ($flag in 'adaptive','ring','overlap','fail','pressure') {
        if ($case.$flag -notmatch '^[01]$') { throw "$flag must be 0 or 1 for $($case.id)" }
    }
    foreach ($key in 'width','height','windowW','windowH','zoom') {
        $value = 0
        if ($case.$key -notmatch '^[0-9]+$' -or ![int]::TryParse($case.$key,[ref]$value) -or
            ($key -ne 'zoom' -and !$value)) { throw "Invalid $key for $($case.id)" }
    }
    $w = [long]$case.width + 2*[int]$case.overlap
    $h = [long]$case.height + 2*[int]$case.overlap
    if ($w -gt 8192 -or $h -gt 8192 -or $w*$h -gt 16777216 -or [int]$case.width -lt 256 -or
        [int]$case.height -lt 256 -or [int]$case.zoom -gt 1000000 -or $case.threshold -notin '8','16' -or
        $case.preview -notin '2','4') { throw "Invalid renderer options for $($case.id)" }
    if ($case.mode -eq 'shots' -and $case.positions -notmatch '^(100|[0-9]{1,2})(;(100|[0-9]{1,2}))*$') { throw 'Invalid positions' }
    if ($case.mode -eq 'dpi') {
        foreach ($key in 'otherX','otherY') {
            $value = 0
            if (![int]::TryParse($case.$key,[ref]$value)) { throw "Missing or invalid $key for $($case.id)" }
        }
    }
    if ($case.monitor -notin [Windows.Forms.Screen]::AllScreens.DeviceName) { throw "Unknown monitor for $($case.id)" }
}
foreach ($case in $cases) {
    $dir = (New-Item -ItemType Directory -Path (Join-Path $Output $case.id)).FullName
    $trace = Join-Path $dir 'views.csv'
    $pdf = (Resolve-Path -LiteralPath $case.pdf).Path
    $window = @{
        normalWidth = [int]$case.windowW; normalHeight = [int]$case.windowH
        normalOffsetX = 12; normalOffsetY = 12; monitorDevice = $case.monitor; maximized = $false
    }
    $data = @{schemaVersion=1; AskToSetAsDefaultPdfViewer='false'; OpenFilesInExistingWindow='false'; WindowState=($window | ConvertTo-Json -Compress)}
    [IO.File]::WriteAllText((Join-Path $settings 'settings.json'),($data | ConvertTo-Json))
    # Pass controls to this child only, including when a run fails.
    $launch = [Diagnostics.ProcessStartInfo]::new($exePath,('"'+$pdf+'"'))
    $launch.UseShellExecute = $false
    $launch.WindowStyle = 'Hidden'
    $launch.EnvironmentVariables['URPDF_BENCH_DIR'] = $dir
    foreach ($option in 'width','height','ring','overlap','preview','threshold','adaptive','zoom','fail','pressure') {
        $launch.EnvironmentVariables["URPDF_BENCH_$option"] = $case.$option
    }
    $process = [Diagnostics.Process]::Start($launch)
    $failed = $false
    try {
        Wait-RenderIdle
        $idle = [Diagnostics.Stopwatch]::StartNew()
        $process.Refresh()
        $hw = $process.MainWindowHandle
        $r = New-Object RenderWindow+Rect
        if (![RenderWindow]::GetWindowRect($hw,[ref]$r)) { throw 'Missing window' }
        if ($case.mode -ne 'open') {
            $root = [Windows.Automation.AutomationElement]::FromHandle($hw)
            $sc = (Get-RenderControl 'PdfScrollViewer').GetCurrentPattern([Windows.Automation.ScrollPattern]::Pattern)
        }
        $first = $lastSample
        if ($r.r-$r.x -ne [int]$case.windowW -or $r.b-$r.y -ne [int]$case.windowH) {
            throw "Unexpected window dimensions in $($case.id)"
        }
        "$($r.r-$r.x),$($r.b-$r.y),$($first.dpi)" | Set-Content -LiteralPath (Join-Path $dir 'window.csv')
        "$($case.id) $($r.r-$r.x)x$($r.b-$r.y) dpi=$($first.dpi) zoom=$($first.zoom) first=$($first.firstPage) complete=$($first.complete) missing=$($first.missingTiles)"
        if ($case.mode -eq 'open') {
            # Measure from the first source attachment, including the remaining
            # tile and prefetch work. Use the same steady clock as the trace.
            $attached = Import-Csv -LiteralPath $trace | Where-Object { $_.firstPage -and [double]$_.firstPage -ge 0 } | Select-Object -First 1
            if (!$attached) { throw "No first page attachment for $($case.id)" }
            $remaining = 1500 - ([double]$first.ms - [double]$attached.ms) - $idle.ElapsedMilliseconds
            if ($remaining -gt 0) { Start-Sleep -Milliseconds ([int]$remaining) }
            $process.Refresh()
            "$($r.r-$r.x),$($r.b-$r.y),$($process.WorkingSet64),$($process.PrivateMemorySize64),$($process.PeakWorkingSet64)" |
                Set-Content -LiteralPath (Join-Path $dir 'memory.csv')
        }
        if ($case.mode -in 'book','rotate') {
            (Get-RenderControl 'BookViewButton').GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
            Wait-RenderIdle 300
        }
        if ($case.mode -in 'route','book','stress') {
            $dx = Get-RenderStep $sc.Current.HorizontalViewSize
            $dy = Get-RenderStep $sc.Current.VerticalViewSize
            $clock = [Diagnostics.Stopwatch]::StartNew()
            $start = [double]::Parse($first.ms,[Globalization.CultureInfo]::InvariantCulture)
            $steps = @([int]$lastSample.view)
            foreach ($step in @(@($dx,0),@($dx,$dy))) {
                Invoke-RenderStep $step[0] $step[1]
                $steps += [int]$lastSample.view
            }
            $steps -join ',' | Set-Content -LiteralPath (Join-Path $dir 'steps.csv')
            $begin = $lastSample.ms
            $n = if ($case.mode -eq 'stress') { 8 } else { 1 }
            for ($k=0;$k -lt $n;$k++) {
                foreach ($i in (1..12 + 11..0)) {
                    Set-RenderScroll ([Math]::Min(100.0,$dx*(1+$i/12))) ([Math]::Min(100.0,$dy*(1+$i/12)))
                    Start-Sleep -Milliseconds 14
                }
                Wait-RenderIdle 65
            }
            $end = $lastSample.ms
            Invoke-RenderStep 0 0
            "$start,$($clock.ElapsedMilliseconds),$dx,$dy,$begin,$end" | Set-Content -LiteralPath (Join-Path $dir 'route.csv')
        }
        if ($case.mode -eq 'dpi') {
            Set-RenderScroll 50 50
            Wait-RenderIdle 400
            Save-RenderImage 'before'
            foreach ($target in @(@($case.otherX,$case.otherY,'other'),@($r.x,$r.y,'after'))) {
                [void][RenderWindow]::SetWindowPos($hw,[IntPtr]::Zero,[int]$target[0],[int]$target[1],0,0,21)
                Wait-RenderIdle 900
                Save-RenderImage $target[2]
            }
        }
        if ($case.mode -eq 'edge') {
            Save-RenderImage 'start'
            foreach ($position in @(@(100,100),@(0,100),@(100,0),@(0,0))) {
                Set-RenderScroll $position[0] $position[1]
                Wait-RenderIdle 200
                Save-RenderImage "$($position[0])-$($position[1])"
            }
        }
        if ($case.mode -eq 'close') {
            Set-RenderScroll 90 90
            Start-Sleep -Milliseconds 18
        }
        if ($case.mode -eq 'rotate') {
            foreach ($angle in 0,90,180,270) {
                if ($angle) {
                    (Get-RenderControl 'RotateButton').GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
                    Wait-RenderIdle 400
                }
                Set-RenderScroll 100 100
                Wait-RenderIdle 250
                Save-RenderImage "edge-$angle"
                Set-RenderScroll 50 0
                Wait-RenderIdle 250
                Save-RenderImage "spread-$angle"
            }
        }
        if ($case.mode -eq 'zoom') {
            foreach ($button in ('ZoomInButton','ZoomOutButton') * 3) {
                (Get-RenderControl $button).GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
                Wait-RenderIdle 750
            }
            $area = [Windows.Forms.Screen]::FromHandle($hw).WorkingArea
            $wide = [Math]::Min(2160,$area.Width-24)
            $narrow = [Math]::Min(1350,[int]($wide*0.75))
            $height = [Math]::Min(1000,$area.Height-24)
            foreach ($width in $narrow,$wide,$narrow,$wide) {
                [void][RenderWindow]::SetWindowPos($hw,[IntPtr]::Zero,0,0,$width,$height,22)
                Wait-RenderIdle 300
            }
        }
        if ($case.mode -eq 'shots') {
            foreach ($y in ($case.positions -split ';')) {
                if ([int]$y -gt 0) { Set-RenderScroll 50 ([int]$y); Wait-RenderIdle 350 }
                Save-RenderImage $y
            }
        }
    }
    catch {
        $failed = $true
        throw
    }
    finally {
        try {
            if (!$process.HasExited) {
                [void]$process.CloseMainWindow()
                if (!$process.WaitForExit(6000)) { throw "Window did not close for $($case.id)" }
            }
            if ($process.ExitCode) { throw "Exit code $($process.ExitCode) for $($case.id)" }
        }
        catch {
            $cleanupError = $_
            try {
                if (!$process.HasExited) { $process.Kill(); [void]$process.WaitForExit(6000) }
            }
            catch { Write-Warning "Unable to stop benchmark process $($process.Id): $_" }
            if (!$failed) { throw $cleanupError }
            Write-Warning $cleanupError
        }
        finally { $process.Dispose() }
    }
}
