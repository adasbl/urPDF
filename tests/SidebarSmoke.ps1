# Run from the repository root with an unpackaged build and a wide desktop.
param([string]$Exe = 'out/msi/x64/Release/bin/urPDF.exe')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
if (Get-Process urPDF -ErrorAction SilentlyContinue) { throw 'Close existing urPDF windows before running this smoke test.' }

function New-SidebarFixture($path) {
    $kids = (1..50 | ForEach-Object { "$($_ + 5) 0 R" }) -join ' '
    $objects = @(
        '<< /Type /Catalog /Pages 2 0 R /Outlines 3 0 R >>'
        "<< /Type /Pages /Count 50 /Kids [$kids] >>"
        '<< /Type /Outlines /First 4 0 R /Last 5 0 R /Count 2 >>'
        '<< /Title (Chapter seven) /Parent 3 0 R /Next 5 0 R /Dest [12 0 R /Fit] >>'
        '<< /Title (Section seven) /Parent 3 0 R /Prev 4 0 R /Dest [12 0 R /XYZ 0 760 0] >>'
    )
    $objects += 1..50 | ForEach-Object { '<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] /Resources << >> >>' }
    $pdf = "%PDF-1.4`n"
    $xref = "xref`n0 56`n0000000000 65535 f `n"
    $id = 0
    foreach ($object in $objects) {
        $xref += "{0:D10} 00000 n `n" -f $pdf.Length
        $id++
        $pdf += "$id 0 obj`n$object`nendobj`n"
    }
    $pdf += "$xref" + "trailer << /Size 56 /Root 1 0 R >>`nstartxref`n$($pdf.Length)`n%%EOF`n"
    [IO.File]::WriteAllText($path, $pdf, [Text.Encoding]::ASCII)
}

function Find-SidebarControl($id, [switch]$ByName) {
    $property = if ($ByName) { [Windows.Automation.AutomationElement]::NameProperty }
                else { [Windows.Automation.AutomationElement]::AutomationIdProperty }
    $condition = [Windows.Automation.PropertyCondition]::new($property, $id)
    $root.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
}
function Wait-SidebarState($description, [scriptblock]$test) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    while (-not (& $test)) {
        if ($timer.ElapsedMilliseconds -gt 6000) { throw "Timeout: $description" }
        Start-Sleep -Milliseconds 50
    }
}
function Invoke-SidebarControl($element) {
    $element.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}
$fixture = Join-Path ([IO.Path]::GetTempPath()) ("sidebar-" + [guid]::NewGuid() + ".pdf")
$app = $null
try {
    New-SidebarFixture $fixture
    $app = Start-Process -FilePath $Exe -ArgumentList ('"' + $fixture + '"') -WindowStyle Hidden -PassThru
    Wait-SidebarState 'window' { $app.Refresh(); $app.MainWindowHandle -ne 0 }
    $root = [Windows.Automation.AutomationElement]::FromHandle($app.MainWindowHandle)
    Wait-SidebarState 'loaded document' { (Find-SidebarControl SidebarToggle).Current.IsEnabled }
    $toggle = (Find-SidebarControl SidebarToggle).GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
    $box = (Find-SidebarControl InputBox).GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    $toggle.Toggle()
    Wait-SidebarState 'thumbnails' { Find-SidebarControl 'Page 1' -ByName }
    Start-Sleep -Milliseconds 500
    Invoke-SidebarControl (Find-SidebarControl BookViewButton)
    Start-Sleep -Milliseconds 750
    Invoke-SidebarControl (Find-SidebarControl 'Page 3' -ByName)
    Wait-SidebarState 'first page of spread' { $box.Current.Value -eq '3' }
    Start-Sleep -Milliseconds 500
    Invoke-SidebarControl (Find-SidebarControl 'Page 4' -ByName)
    Start-Sleep -Milliseconds 350
    $selection = (Find-SidebarControl ThumbnailList).GetCurrentPattern([Windows.Automation.SelectionPattern]::Pattern)
    if ($selection.Current.GetSelection()[0].Current.Name -ne "Page $($box.Current.Value)") {
        throw 'Same-row click left the thumbnail selection out of sync.'
    }
    Invoke-SidebarControl (Find-SidebarControl BookViewButton)
    Start-Sleep -Milliseconds 750
    $list = (Find-SidebarControl ThumbnailList).GetCurrentPattern([Windows.Automation.ScrollPattern]::Pattern)
    $list.SetScrollPercent(-1, 60)
    Wait-SidebarState 'distant page' { (Find-SidebarControl 'Page 30' -ByName).Current.BoundingRectangle.Width -gt 0 }
    $before = $list.Current.VerticalScrollPercent
    Invoke-SidebarControl (Find-SidebarControl FullscreenButton)
    Wait-SidebarState 'hidden sidebar' { !(Find-SidebarControl SidebarTabs) }
    Start-Sleep -Milliseconds 700
    Add-Type -AssemblyName System.Windows.Forms
    if (!('SidebarWindow' -as [type])) {
        Add-Type 'using System; using System.Runtime.InteropServices; public class SidebarWindow { [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow(); }'
    }
    if ([SidebarWindow]::GetForegroundWindow() -ne $app.MainWindowHandle) { throw 'Test window lost focus.' }
    [Windows.Forms.SendKeys]::SendWait('{ESC}')
    Wait-SidebarState 'restored sidebar' { Find-SidebarControl ThumbnailList }
    Start-Sleep -Milliseconds 600
    $list = (Find-SidebarControl ThumbnailList).GetCurrentPattern([Windows.Automation.ScrollPattern]::Pattern)
    if ([math]::Abs($before - $list.Current.VerticalScrollPercent) -gt 0.1) { throw 'Lost sidebar scroll position.' }
    Invoke-SidebarControl (Find-SidebarControl 'Page 30' -ByName)
    Start-Sleep -Milliseconds 60
    $toggle.Toggle()
    Wait-SidebarState 'close during navigation to page 30' { $box.Current.Value -eq '30' }
    Start-Sleep -Milliseconds 500
    if ($box.Current.Value -ne '30') { throw 'Closing the sidebar restored an intermediate page.' }
    $toggle.Toggle()
    Wait-SidebarState 'outline tab' { Find-SidebarControl Outline -ByName }
    (Find-SidebarControl Outline -ByName).GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Wait-SidebarState 'bookmarks' { Find-SidebarControl 'Section seven' -ByName }
    foreach ($angle in 0,90,180,270) {
        if ($angle) {
            Invoke-SidebarControl (Find-SidebarControl RotateButton)
            Start-Sleep -Milliseconds 800
        }
        Invoke-SidebarControl (Find-SidebarControl 'Section seven' -ByName)
        Start-Sleep -Milliseconds 800
        $section = Find-SidebarControl 'Section seven' -ByName
        if (!$section.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Current.IsSelected) {
            throw 'Lost selection between two bookmarks on the same page.'
        }
        if ($box.Current.Value -ne '7') { throw "Bookmark at $angle degrees reached page $($box.Current.Value)." }
    }
    'Sidebar navigation passed.'
}
finally {
    if ($app -and !$app.HasExited) { [void]$app.CloseMainWindow(); [void]$app.WaitForExit(5000) }
    Remove-Item -LiteralPath $fixture -ErrorAction SilentlyContinue
}
