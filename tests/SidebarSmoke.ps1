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
        '<< /Type /Outlines /First 4 0 R /Last 56 0 R /Count 3 >>'
        '<< /Title (Chapter seven) /Parent 3 0 R /Next 5 0 R /Dest [12 0 R /Fit] >>'
        '<< /Title (Section seven) /Parent 3 0 R /Prev 4 0 R /Next 56 0 R /Dest [12 0 R /XYZ 0 760 0] >>'
    )
    $objects += 1..50 | ForEach-Object { '<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] /Resources << >> >>' }
    $objects += '<< /Title (Chapter eight) /Parent 3 0 R /Prev 5 0 R /First 57 0 R /Last 57 0 R /Count -1 /Dest [13 0 R /Fit] >>'
    $objects += '<< /Title (Nested section) /Parent 56 0 R /Dest [14 0 R /Fit] >>'
    $pdf = "%PDF-1.4`n"
    $xref = "xref`n0 58`n0000000000 65535 f `n"
    $id = 0
    foreach ($object in $objects) {
        $xref += "{0:D10} 00000 n `n" -f $pdf.Length
        $id++
        $pdf += "$id 0 obj`n$object`nendobj`n"
    }
    $pdf += "$xref" + "trailer << /Size 58 /Root 1 0 R >>`nstartxref`n$($pdf.Length)`n%%EOF`n"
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
    $viewer = (Find-SidebarControl PdfScrollViewer).GetCurrentPattern([Windows.Automation.ScrollPattern]::Pattern)
    $third = Find-SidebarControl 'Page 3' -ByName
    Invoke-SidebarControl (Find-SidebarControl BookViewButton)
    Invoke-SidebarControl $third
    Wait-SidebarState 'first page of spread' { $box.Current.Value -eq '3' }
    Start-Sleep -Milliseconds 500
    Invoke-SidebarControl (Find-SidebarControl 'Page 4' -ByName)
    Start-Sleep -Milliseconds 350
    $selection = (Find-SidebarControl ThumbnailList).GetCurrentPattern([Windows.Automation.SelectionPattern]::Pattern)
    if ($selection.Current.GetSelection()[0].Current.Name -ne "Page $($box.Current.Value)") {
        throw 'Same-row click left the thumbnail selection out of sync.'
    }
    (Find-SidebarControl Outline -ByName).GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Wait-SidebarState 'right-hand bookmark' { Find-SidebarControl 'Chapter eight' -ByName }
    Invoke-SidebarControl (Find-SidebarControl 'Chapter eight' -ByName)
    Wait-SidebarState 'spread 7-8' { $box.Current.Value -eq '7' }
    Start-Sleep -Milliseconds 500
    if (!(Find-SidebarControl 'Chapter eight' -ByName).GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Current.IsSelected) {
        throw 'Lost the selected bookmark on the right page of the spread.'
    }
    (Find-SidebarControl Pages -ByName).GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Invoke-SidebarControl (Find-SidebarControl BookViewButton)
    Start-Sleep -Milliseconds 750
    $list = (Find-SidebarControl ThumbnailList).GetCurrentPattern([Windows.Automation.ScrollPattern]::Pattern)
    $list.SetScrollPercent(-1, 60)
    Wait-SidebarState 'distant page' { (Find-SidebarControl 'Page 30' -ByName).Current.BoundingRectangle.Width -gt 0 }
    Start-Sleep -Milliseconds 500
    $before = $list.Current.VerticalScrollPercent
    Invoke-SidebarControl (Find-SidebarControl FullscreenButton)
    Wait-SidebarState 'hidden sidebar' { !(Find-SidebarControl SidebarTabs) }
    Start-Sleep -Milliseconds 700
    $viewer.SetScrollPercent(-1, 50)
    Wait-SidebarState 'page change in fullscreen' { [int]$box.Current.Value -gt 20 }
    Start-Sleep -Milliseconds 400
    Add-Type -AssemblyName System.Windows.Forms
    if (!('SidebarWindow' -as [type])) {
        Add-Type 'using System; using System.Runtime.InteropServices; public class SidebarWindow { [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow(); }'
    }
    if ([SidebarWindow]::GetForegroundWindow() -ne $app.MainWindowHandle) { throw 'Test window lost focus.' }
    [Windows.Forms.SendKeys]::SendWait('{ESC}')
    Wait-SidebarState 'restored sidebar' { Find-SidebarControl ThumbnailList }
    Start-Sleep -Milliseconds 600
    $list = (Find-SidebarControl ThumbnailList).GetCurrentPattern([Windows.Automation.ScrollPattern]::Pattern)
    if ([math]::Abs($before - $list.Current.VerticalScrollPercent) -gt 0.1) { throw "Lost sidebar scroll position: $before to $($list.Current.VerticalScrollPercent), page $($box.Current.Value)." }
    if ($selection.Current.GetSelection()[0].Current.Name -ne "Page $($box.Current.Value)") {
        throw 'Stale selection after navigating in fullscreen.'
    }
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
        $viewer.SetScrollPercent(-1, 0)
        Wait-SidebarState 'return to first page' { $box.Current.Value -eq '1' }
        Wait-SidebarState 'bookmark after scrolling' { Find-SidebarControl 'Section seven' -ByName }
        Invoke-SidebarControl (Find-SidebarControl 'Section seven' -ByName)
        Start-Sleep -Milliseconds 800
        $section = Find-SidebarControl 'Section seven' -ByName
        if (!$section.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Current.IsSelected) {
            throw 'Lost selection between two bookmarks on the same page.'
        }
        if ($box.Current.Value -ne '7') { throw "Bookmark at $angle degrees reached page $($box.Current.Value)." }
    }
    $window = $root.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern)
    $original = $window.Current.WindowVisualState
    $other = if ($original -eq 'Maximized') { 'Normal' } else { 'Maximized' }
    Invoke-SidebarControl (Find-SidebarControl Settings -ByName)
    Wait-SidebarState 'settings overlay' { !(Find-SidebarControl SidebarToggle).Current.IsEnabled }
    try {
        $window.SetWindowVisualState($other)
        Wait-SidebarState 'resized settings' { $window.Current.WindowVisualState -eq $other }
        Start-Sleep -Milliseconds 500
        if ([SidebarWindow]::GetForegroundWindow() -ne $app.MainWindowHandle) { throw 'Test window lost focus.' }
        [Windows.Forms.SendKeys]::SendWait('{ESC}')
        Wait-SidebarState 'settings closed' { (Find-SidebarControl SidebarToggle).Current.IsEnabled }
        if ($toggle.Current.ToggleState -ne 'On') { throw 'Resizing settings closed the sidebar.' }
    }
    finally { $window.SetWindowVisualState($original) }
    Wait-SidebarState 'window restored' { $window.Current.WindowVisualState -eq $original }
    Start-Sleep -Milliseconds 600
    $chapter = (Find-SidebarControl 'Chapter eight' -ByName).GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern)
    $chapter.Expand()
    Wait-SidebarState 'expanded outline' { Find-SidebarControl 'Nested section' -ByName }
    Invoke-SidebarControl (Find-SidebarControl NewTabSplitButton)
    Wait-SidebarState 'blank tab' { !(Find-SidebarControl SidebarToggle).Current.IsEnabled }
    $document = Find-SidebarControl ([IO.Path]::GetFileName($fixture)) -ByName
    $document.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Wait-SidebarState 'restored expanded outline' { Find-SidebarControl 'Nested section' -ByName }
    'Sidebar navigation passed.'
}
finally {
    if ($app -and !$app.HasExited) { [void]$app.CloseMainWindow(); [void]$app.WaitForExit(5000) }
    Remove-Item -LiteralPath $fixture -ErrorAction SilentlyContinue
}
