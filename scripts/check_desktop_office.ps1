#Requires -Version 7.0
# Optional reference test on a Windows desktop with licensed Word and Excel.
# Never opens supplied Office documents. All fixtures are local and generated here.
[CmdletBinding()]
param (
    [string] $Binary = 'target/release/rusty-office.exe',
    [switch] $ProbeOnly,
    [switch] $CheckCommands
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$haveWord = $IsWindows -and $null -ne [type]::GetTypeFromProgID('Word.Application')
$haveExcel = $IsWindows -and $null -ne [type]::GetTypeFromProgID('Excel.Application')
Write-Output "Word installed = $haveWord | Excel installed = $haveExcel"
if ($ProbeOnly) { return }
if (!$CheckCommands -and !($haveWord -and $haveExcel)) {
    throw 'Install and activate desktop Word and Excel to run the reference checks.'
}
$Binary = (Resolve-Path -LiteralPath $Binary).Path
$work = Join-Path ([IO.Path]::GetTempPath()) ([Guid]::NewGuid().ToString('N'))
[void] [IO.Directory]::CreateDirectory($work)
$word = $excel = $doc = $book = $sheet = $null

function Invoke-OfficeCli {
    & $Binary @args
    if ($LASTEXITCODE -ne 0) { throw "Rusty Office failed in $($args[0])" }
}

function Set-FixtureContent {
    param ($Source, $Destination, $Request)
    $file = Join-Path $work 'edit.json'
    [IO.File]::WriteAllText($file, $Request, [Text.UTF8Encoding]::new($false))
    Invoke-OfficeCli edit $Source $Destination $file
}

try {
    $wordIn = Join-Path $work 'input.docx'
    $wordOut = Join-Path $work 'edited.docx'
    $excelIn = Join-Path $work 'input.xlsx'
    $excelOut = Join-Path $work 'edited.xlsx'
    $reviewed = Join-Path $work 'reviewed.docx'
    $sorted = Join-Path $work 'sorted.xlsx'
    $filtered = Join-Path $work 'filtered.xlsx'
    if ($CheckCommands) {
        # Run the same command sequence in CI, even when Office is unavailable.
        $fixture = Join-Path $work 'empty.docx'
        Invoke-OfficeCli new-word $fixture
        Set-FixtureContent $fixture $wordIn '{"op":"word","edits":[{"op":"paragraph","text":"Order 310"}]}'
        $fixture = Join-Path $work 'empty.xlsx'
        Invoke-OfficeCli new-excel $fixture Sales
        Set-FixtureContent $fixture $excelIn '{"op":"excel","edits":[{"sheet":"Sales","at":"A1","values":[["Region","Qty","Price","Total"],["North",2,3,{"formula":"=B2*C2"}],["South",4,5,{"formula":"=B3*C3"}]]}]}'
    } else {
        $word = New-Object -ComObject Word.Application
        $word.AutomationSecurity = 3
        $word.DisplayAlerts = 0
        $word.Visible = $false
        $doc = $word.Documents.Add()
        $doc.Content.Text = 'Order 310'
        $doc.Range(0,5).Font.Bold = -1
        $doc.Sections.Item(1).Headers.Item(1).Range.Text = 'Original header'
        $doc.SaveAs2($wordIn, 12)
        $doc.Close(0)
        $doc = $null
        $excel = New-Object -ComObject Excel.Application
        $excel.AutomationSecurity = 3
        $excel.DisplayAlerts = $false
        $excel.Visible = $false
        $book = $excel.Workbooks.Add(-4167)
        $sheet = $book.Worksheets.Item(1)
        $sheet.Name = 'Sales'
        $sheet.Range('A1').Value2 = 'Region'
        $sheet.Range('B1').Value2 = 'Qty'
        $sheet.Range('C1').Value2 = 'Price'
        $sheet.Range('D1').Value2 = 'Total'
        $sheet.Range('A2').Value2 = 'North'
        $sheet.Range('A3').Value2 = 'South'
        $sheet.Range('B2').Value2 = 2.0
        $sheet.Range('B3').Value2 = 4.0
        $sheet.Range('C2').Value2 = 3.0
        $sheet.Range('C3').Value2 = 5.0
        $sheet.Range('D2').Formula = '=B2*C2'
        $sheet.Range('D3').Formula = '=B3*C3'
        $sheet.Range('A1:D1').Font.Bold = $true
        $book.SaveAs($excelIn, 51)
        $book.Close($false)
        $sheet = $book = $null
    }

    Set-FixtureContent $wordIn $wordOut '{"op":"word","edits":[{"op":"patch_text","paragraph":0,"from":"Order 310","text":"Order 311"},{"op":"patch_format","paragraph":0,"from":"Order 311","spans":[{"start":6,"end":9,"font":{"italic":true}}]}]}'
    Set-FixtureContent $wordOut $reviewed '{"op":"word","edits":[{"op":"patch_comment","paragraph":0,"from":"Order 311","start":6,"end":9,"id":1,"text":"Confirm this number","author":"Review"}]}'
    Set-FixtureContent $excelIn $excelOut '{"op":"excel","edits":[{"sheet":"Sales","at":"B2","values":[[7]]}]}'
    Set-FixtureContent $excelOut $sorted '{"op":"sort_range","sheet":"Sales","range":"A1:D3","column":2,"header":true,"descending":false}'
    Set-FixtureContent $sorted $filtered '{"op":"change_layout","sheet":"Sales","changes":[{"action":"auto_filter","range":"A1:D3","filters":[{"column":1,"values":["North"],"blank":false}]}]}'
    $tracked = Join-Path $work 'tracked.docx'
    $accepted = Join-Path $work 'accepted.docx'
    $chart = Join-Path $work 'chart.xlsx'
    $pivot = Join-Path $work 'pivot.xlsx'
    $expanded = Join-Path $work 'expanded.xlsx'
    Set-FixtureContent $wordIn $tracked '{"op":"track_change","change":{"paragraph":0,"from":"Order 310","start":6,"end":9,"text":"312","author":"Review"}}'
    Set-FixtureContent $tracked $accepted '{"op":"review_decision","accept":true}'
    Set-FixtureContent $excelOut $expanded '{"op":"shift_cells","sheet":"Sales","axis":"row","index":3,"count":2,"delete":false}'
    Set-FixtureContent $excelOut $chart '{"op":"edit_chart","sheet":"Sales","chart":{"action":"create","kind":"column","title":"Orders","range":"A1:B3","anchor":"F1"}}'
    Set-FixtureContent $excelOut $pivot '{"op":"pivot_table","pivot":{"sheet":"Sales","range":"A1:D3","target":"Summary","row":1,"value":2,"function":"sum"}}'
    if ($CheckCommands) {
        $value = Invoke-OfficeCli info $filtered | ConvertFrom-Json
        if ($value.result.sheets[0] -ne 'Sales') { throw 'Fixture did not round-trip.' }
        Write-Output 'CLI fixtures passed. No Microsoft applications were launched.'
    } else {
        $doc = $word.Documents.Open($reviewed, $false, $true, $false)
        if ($doc.Content.Text.Trim() -ne 'Order 311' -or
            $doc.Comments.Count -ne 1 -or $doc.Comments.Item(1).Range.Text.Trim() -ne 'Confirm this number' -or
            $doc.Comments.Item(1).Scope.Text -ne '311' -or
            $doc.Range(0,5).Font.Bold -ne -1 -or $doc.Range(6,9).Font.Italic -ne -1 -or
            $doc.Sections.Item(1).Headers.Item(1).Range.Text.Trim() -ne 'Original header') {
            throw 'Unexpected content or styles after opening edited DOCX in Word.'
        }
        $book = $excel.Workbooks.Open($filtered, 0, $true)
        $sheet = $book.Worksheets.Item('Sales')
        $sheet.Calculate()
        if ($sheet.Range('D2').Formula -ne '=B2*C2' -or $sheet.Range('D2').Value2 -ne 20 -or
            $sheet.Range('D3').Formula -ne '=B3*C3' -or $sheet.Range('D3').Value2 -ne 21 -or
            $sheet.Range('A2').Value2 -ne 'South' -or !$sheet.Range('A2').EntireRow.Hidden -or
            $sheet.Range('A3').EntireRow.Hidden -or !$sheet.Range('A1').Font.Bold) {
            throw 'Unexpected values, filter, formula or styles after opening edited XLSX in Excel.'
        }
        $doc.Close(0)
        $doc = $word.Documents.Open($tracked, $false, $true, $false)
        if ($doc.Revisions.Count -lt 1 -or $doc.Revisions.Item(1).Author -ne 'Review') {
            throw 'Missing tracked text change in Word.'
        }
        $doc.AcceptAllRevisions()
        if ($doc.Content.Text.Trim() -ne 'Order 312') { throw 'Word accepted different text.' }
        $doc.Close(0)
        $doc = $word.Documents.Open($accepted, $false, $true, $false)
        if ($doc.Content.Text.Trim() -ne 'Order 312' -or $doc.Revisions.Count -ne 0) {
            throw 'Word did not see the accepted text.'
        }
        $book.Close($false)
        $book = $excel.Workbooks.Open($expanded, 0, $true)
        $sheet = $book.Worksheets.Item('Sales')
        $sheet.Calculate()
        if ($sheet.Range('D5').Formula -ne '=B5*C5' -or $sheet.Range('D5').Value2 -ne 20) {
            throw 'Incorrect reference after row insertion.'
        }
        $book.Close($false)
        $book = $excel.Workbooks.Open($chart, 0, $true)
        $sheet = $book.Worksheets.Item('Sales')
        if ($sheet.ChartObjects().Count -ne 1 -or $sheet.ChartObjects(1).Chart.ChartTitle.Text -ne 'Orders') {
            throw 'Excel did not read the generated chart.'
        }
        $book.Close($false)
        $book = $excel.Workbooks.Open($pivot, 0, $true)
        $sheet = $book.Worksheets.Item('Summary')
        if ($sheet.PivotTables().Count -ne 1 -or $sheet.Range('B4').Value2 -ne 11) {
            throw 'Incorrect pivot table or totals in Excel.'
        }
        $book.Worksheets.Item('Sales').Range('B2').Value2 = 9.0
        if (!$sheet.PivotTables(1).RefreshTable() -or $sheet.Range('B4').Value2 -ne 13) {
            throw 'Excel could not refresh the generated PivotCache.'
        }
        Write-Output "Round trip passed on Word $($word.Version) and Excel $($excel.Version)."
    }
} finally {
    if ($null -ne $book) { try { $book.Close($false) } catch { Write-Warning $_ } }
    if ($null -ne $doc) { try { $doc.Close(0) } catch { Write-Warning $_ } }
    if ($null -ne $excel) { try { $excel.Quit() } catch { Write-Warning $_ } }
    if ($null -ne $word) { try { $word.Quit(0) } catch { Write-Warning $_ } }
    $sheet = $book = $doc = $excel = $word = $null
    [GC]::Collect()
    [GC]::WaitForPendingFinalizers()
    Remove-Item -Recurse -Force -LiteralPath $work
}
