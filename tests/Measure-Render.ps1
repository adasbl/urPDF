# Run from the repository root with an unpackaged RenderBenchmark build.
param(
    [Parameter(Mandatory)][string]$Matrix,
    [Parameter(Mandatory)][string]$Output,
    [string]$Exe = 'out/msi-benchmark/x64/Release/bin/urPDF.exe'
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes,System.Drawing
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
    $root.FindFirst([Windows.Automation.TreeScope]::Descendants,$condition)
}
function Wait-RenderIdle([int]$minMs = 50, [int]$afterView = -1) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 15
        if ($process.HasExited) { throw "Early exit $($process.ExitCode)" }
        if ($watch.ElapsedMilliseconds -gt 12000) { throw "Timeout waiting for $trace" }
        if ($watch.ElapsedMilliseconds -ge $minMs -and (Test-Path $trace)) {
            $line = Get-Content -LiteralPath $trace -Tail 1
            if (!$line) { continue }
            $fields = $line -split ','
            if ($fields[38] -eq '0' -and [int]$fields[1] -gt $afterView) { return }
        }
    } while ($true)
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

foreach ($case in Import-Csv $Matrix) {
    if ($case.id -notmatch '^[a-zA-Z0-9_-]+$') { throw 'Invalid run name' }
    $dir = (New-Item -ItemType Directory -Path (Join-Path $Output $case.id)).FullName
    $trace = Join-Path $dir 'views.csv'
    $pdf = (Resolve-Path -LiteralPath $case.pdf).Path
    $window = @{
        normalWidth = [int]$case.windowW; normalHeight = [int]$case.windowH
        normalOffsetX = 12; normalOffsetY = 12; monitorDevice = $case.monitor; maximized = $false
    }
    $data = @{schemaVersion=1; AskToSetAsDefaultPdfViewer='false'; OpenFilesInExistingWindow='false'; WindowState=($window | ConvertTo-Json -Compress)}
    [IO.File]::WriteAllText((Join-Path $settings 'settings.json'),($data | ConvertTo-Json))
    $env:URPDF_BENCH_DIR = $dir
    foreach ($option in 'width','height','ring','overlap','preview','threshold','adaptive','zoom','fail','pressure') {
        [Environment]::SetEnvironmentVariable("URPDF_BENCH_$option",$case.$option)
    }
    $process = Start-Process $exePath -ArgumentList ('"'+$pdf+'"') -PassThru -WindowStyle Hidden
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
        $first = Import-Csv $trace | Select-Object -Last 1
        if ($r.r-$r.x -ne [int]$case.windowW -or $r.b-$r.y -ne [int]$case.windowH) {
            throw "Unexpected window dimensions in $($case.id)"
        }
        "$($r.r-$r.x),$($r.b-$r.y),$($first.dpi)" | Set-Content (Join-Path $dir 'window.csv')
        "$($case.id) $($r.r-$r.x)x$($r.b-$r.y) dpi=$($first.dpi) zoom=$($first.zoom) first=$($first.firstPage) complete=$($first.complete) missing=$($first.missingTiles)"
        if ($case.mode -eq 'open') {
            # Measure from the first source attachment, including the remaining
            # tile and prefetch work. Use the same steady clock as the trace.
            $attached = Import-Csv $trace | Where-Object { [double]$_.firstPage -ge 0 } | Select-Object -First 1
            $remaining = 1500 - ([double]$first.ms - [double]$attached.ms) - $idle.ElapsedMilliseconds
            if ($remaining -gt 0) { Start-Sleep -Milliseconds ([int]$remaining) }
            $process.Refresh()
            "$($r.r-$r.x),$($r.b-$r.y),$($process.WorkingSet64),$($process.PrivateMemorySize64),$($process.PeakWorkingSet64)" |
                Set-Content (Join-Path $dir 'memory.csv')
        }
        if ($case.mode -in 'book','rotate') {
            (Get-RenderControl 'BookViewButton').GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
            Wait-RenderIdle 300
        }
        if ($case.mode -in 'route','book','stress') {
            $dx = [Math]::Min(100.0,100*$sc.Current.HorizontalViewSize/(100-$sc.Current.HorizontalViewSize))
            $dy = [Math]::Min(100.0,100*$sc.Current.VerticalViewSize/(100-$sc.Current.VerticalViewSize))
            $clock = [Diagnostics.Stopwatch]::StartNew()
            $start = [double]::Parse($first.ms,[Globalization.CultureInfo]::InvariantCulture)
            foreach ($step in @(@($dx,0),@($dx,$dy))) {
                $before = [int]((Get-Content $trace -Tail 1) -split ',')[1]
                $sc.SetScrollPercent($step[0],$step[1])
                Wait-RenderIdle 30 $before
            }
            $last = Get-Content $trace -Tail 1
            $begin = ($last -split ',')[0]
            $n = if ($case.mode -eq 'stress') { 8 } else { 1 }
            for ($k=0;$k -lt $n;$k++) {
                foreach ($i in (1..12 + 11..0)) {
                    $sc.SetScrollPercent([Math]::Min(100.0,$dx*(1+$i/12)),[Math]::Min(100.0,$dy*(1+$i/12)))
                    Start-Sleep -Milliseconds 14
                }
                Wait-RenderIdle 65
            }
            $last = Get-Content $trace -Tail 1
            $end = ($last -split ',')[0]
            $sc.SetScrollPercent(0,0)
            Wait-RenderIdle 40 ([int]($last -split ',')[1])
            "$start,$($clock.ElapsedMilliseconds),$dx,$dy,$begin,$end" | Set-Content (Join-Path $dir 'route.csv')
        }
        if ($case.mode -eq 'dpi') {
            $sc.SetScrollPercent(50,50)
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
                $sc.SetScrollPercent($position[0],$position[1])
                Wait-RenderIdle 200
                Save-RenderImage "$($position[0])-$($position[1])"
            }
        }
        if ($case.mode -eq 'close') {
            $sc.SetScrollPercent(90,90)
            Start-Sleep -Milliseconds 18
        }
        if ($case.mode -eq 'rotate') {
            foreach ($angle in 0,90,180,270) {
                if ($angle) {
                    (Get-RenderControl 'RotateButton').GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
                    Wait-RenderIdle 400
                }
                $sc.SetScrollPercent(100,100)
                Wait-RenderIdle 250
                Save-RenderImage "edge-$angle"
                $sc.SetScrollPercent(50,0)
                Wait-RenderIdle 250
                Save-RenderImage "spread-$angle"
            }
        }
        if ($case.mode -eq 'zoom') {
            foreach ($button in ('ZoomInButton','ZoomOutButton') * 3) {
                (Get-RenderControl $button).GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
                Wait-RenderIdle 750
            }
            foreach ($width in 1350,2160,1350,2160) {
                [void][RenderWindow]::SetWindowPos($hw,[IntPtr]::Zero,0,0,$width,1000,22)
                Wait-RenderIdle 300
            }
        }
        if ($case.mode -eq 'shots') {
            foreach ($y in ($case.positions -split ';')) {
                if ([int]$y -gt 0) { $sc.SetScrollPercent(50,[int]$y); Wait-RenderIdle 350 }
                Save-RenderImage $y
            }
        }
    }
    finally {
        if (!$process.HasExited) {
            [void]$process.CloseMainWindow()
            if (!$process.WaitForExit(6000)) { throw "Window did not close for $($case.id)" }
        }
        $process.Dispose()
    }
}
