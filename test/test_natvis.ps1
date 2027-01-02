#Requires -PSEdition Desktop
<#
Verify tools/natvis/amc.natvis in the Visual Studio debugger, on the variables of gdb_printers_test.cpp.

Usage: powershell -NoProfile -ExecutionPolicy Bypass -File test_natvis.ps1 <devenv.exe> <natvis_test.exe>
The executable is a Debug build of gdb_printers_test.cpp linked with /NATVIS:amc.natvis.

Visual Studio is driven by its automation model (EnvDTE), without showing its window. It runs with its own settings,
which it keeps in the directories *AmcNatvisTest of %LOCALAPPDATA%\Microsoft\VisualStudio and
%APPDATA%\Microsoft\VisualStudio: the settings of the user are neither read nor changed.
#>
param(
  [Parameter(Mandatory = $true)][string]$Devenv,
  [Parameter(Mandatory = $true)][string]$TestExe
)

$ErrorActionPreference = 'Stop'

# Display string of each variable, followed by the ones of its elements if it has any. The elements of the flat tables
# are sorted, as their order is unspecified, and the characters lose their literal (97 instead of 97 'a').
$expected = [ordered]@{
  # Empty and cleared tables.
  emptyMap               = '{ size=0, dense }'
  emptySet               = '{ size=0, dense }'
  emptyFlatMap           = '{ size=0, flat }'
  emptyFlatSet           = '{ size=0, flat }'
  emptySmallMap          = '{ size=0, inline }'
  emptySmallSet          = '{ size=0, inline }'
  clearedMap             = '{ size=0, dense }'
  clearedFlatMap         = '{ size=0, flat }'

  # Dense tables: holes, stored hashes, alignment of the occupancy bytes.
  singleMap              = '{ size=1, dense } [(7, 70)]'
  denseMapWithHoles      = '{ size=2, dense } [(2, 20), (4, 40)]'
  constRefMap            = '{ size=2, dense } [(2, 20), (4, 40)]'
  stringMap              = '{ size=2, dense } [("alpha", 1), ("gamma", 3)]'
  byteSetAlignedAlive    = '{ size=2, dense } [20, 40]'
  byteSetU16AlignedAlive = '{ size=2, dense } [5, 25]'
  smallSizeTypeSet       = '{ size=2, dense } [100, 300]'

  # Flat tables.
  flatMap                = '{ size=3, flat } [(10, 100), (30, 300), (40, 400)]'
  flatSet                = '{ size=3, flat } [25, 35, 5]'

  # SmallHashMap and SmallHashSet: inline (with a hole, full), on the heap, back inline.
  smallMapInline         = '{ size=2, inline } [(1, 11), (3, 33)]'
  smallMapInlineFull     = '{ size=4, inline } [(1, 10), (2, 20), (3, 30), (4, 40)]'
  smallMapHeap           = '{ size=4, dense } [(2, 20), (3, 30), (5, 50), (6, 60)]'
  smallMapBackInline     = '{ size=2, inline } [(1, 100), (6, 600)]'
  smallStringMapInline   = '{ size=2, inline } [("one", 1), ("three", 3)]'
  smallSetInline         = '{ size=2, inline } [7, 9]'
  smallSetHeap           = '{ size=5, dense } [10, 20, 40, 50, 60]'

  # Maps whose slots have no 'val' member, and maps of std::unique_ptr.
  nestedMap              = '{ size=2, dense } [(1, { size=2, inline }), (2, { size=1, inline })]'
  flatNonStandardLayout  = '{ size=1, flat } [(2, {b=2 })]'
  uniquePtrMap           = '{ size=2, dense } [(2, unique_ptr 20), (4, unique_ptr 40)]'
  uniquePtrSmallMap      = '{ size=2, inline } [(1, unique_ptr 10), (3, unique_ptr 30)]'

  # Iterators: end() and the iterators incremented up to it have a null slot.
  itDenseMap             = '(2, 20)'
  itDenseMapEnd          = 'end'
  itDenseMapIncEnd       = 'end'
  itDenseSet             = '300'
  itFlatMap              = '(30, 300)'
  itFlatMapEnd           = 'end'
  itFlatMapIncEnd        = 'end'
  itFlatSet              = '25'
  itFlatSetEnd           = 'end'
  itFlatSetIncEnd        = 'end'
  itFlatMultiIncEnd      = 'end'
  itSmallInline          = '(3, 33)'
  itConstDenseMap        = '(4, 40)'
  itNestedMap            = '(1, { size=2, inline })'
  itFlatNonStandardLayout = '(2, {b=2 })'
  itUniquePtrMap         = '(4, unique_ptr 40)'
  nestedInsertReturn     = '{position=(2, 20) inserted=true node=empty }'

  # Vectors.
  emptyVector            = '{ size=0, capacity=0 }'
  intVector              = '{ size=3, capacity=8 } [1, 2, 3]'
  stringVector           = '{ size=2, capacity=2 } ["alpha", "beta"]'
  emptySmallVector       = '{ size=0, capacity=4, inline }'
  smallVectorInline      = '{ size=3, capacity=4, inline } [1, 2, 3]'
  smallVectorHeap        = '{ size=6, capacity=8 } [1, 2, 3, 4, 5, 6]'
  smallVectorBackInline  = '{ size=2, capacity=4, inline } [1, 2]'
  charVector             = '{ size=3, capacity=8, inline } [97, 98, 99]'
  fixedVector            = '{ size=2, capacity=5 } [4, 5]'
  emptyFixedVector       = '{ size=0, capacity=3 }'
  inplaceVector          = '{ size=1, capacity=4 } [7]'
  nestedVector           = '{ size=2, capacity=2 } [{ size=2, capacity=2, inline }, { size=1, capacity=2, inline }]'
  largeVector            = "{ size=1000, capacity=1024 } [$(0..999 -join ', ')]"

  # FlatSet and SmallSet, with their iterators. The ones using a std::set or a std::vector have the visualizer of it.
  emptySortedSet         = '{ size=0, capacity=0 }'
  sortedSet              = '{ size=3, capacity=3 } [1, 3, 5]'
  sortedStringSet        = '{ size=2, capacity=2 } ["alpha", "beta"]'
  sortedSetInline        = '{ size=2, capacity=4, inline } [1, 2]'
  sortedSetStdVector     = '{ size=2 } [8, 9]'
  emptyInlineSet         = '{ size=0 }'
  inlineSet              = '{ size=3, inline } [3, 1, 2]'
  largeSet               = '{ size=3 } [4, 5, 6]'
  largeFlatSet           = '{ size=3, capacity=3 } [4, 5, 6]'
  inlineStringSet        = '{ size=1, inline } ["one"]'
  backInlineSet          = '{ size=0 }'
  itInlineSet            = '1'
  itLargeSet             = '5'

  # Node handles.
  emptyNode              = 'empty'
  setNode                = '10'
  stringNode             = '"x"'
  hashSetNode            = '4'
  mapNode                = '{ key=1, mapped=100 }'
  emptyMapNode           = 'empty'
}

# Number of buckets shown for a few tables: a single group, none without index, and many groups.
$expectedBucketCounts = [ordered]@{ emptyMap = 0; emptyFlatMap = 0; smallMapInline = 0; smallMapHeap = 12; flatMap = 12; flatMapMultiChunk = 6144 }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;

[ComImport, Guid("00000016-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IOleMessageFilter {
  [PreserveSig] int HandleInComingCall(int callType, IntPtr caller, int tickCount, IntPtr interfaceInfo);
  [PreserveSig] int RetryRejectedCall(IntPtr callee, int tickCount, int rejectType);
  [PreserveSig] int MessagePending(IntPtr callee, int tickCount, int pendingType);
}

// Retries the calls that Visual Studio rejects while it is busy, for one minute.
public class RetryMessageFilter : IOleMessageFilter {
  [DllImport("ole32.dll")]
  static extern int CoRegisterMessageFilter(IOleMessageFilter filter, out IOleMessageFilter previous);

  public static void Register() {
    IOleMessageFilter previous;
    CoRegisterMessageFilter(new RetryMessageFilter(), out previous);
  }

  public int HandleInComingCall(int callType, IntPtr caller, int tickCount, IntPtr interfaceInfo) { return 0; }
  public int RetryRejectedCall(IntPtr callee, int tickCount, int rejectType) { return tickCount < 60000 ? 200 : -1; }
  public int MessagePending(IntPtr callee, int tickCount, int pendingType) { return 2; }
}

public static class RunningObjects {
  [DllImport("ole32.dll")] static extern int GetRunningObjectTable(int reserved, out IRunningObjectTable table);
  [DllImport("ole32.dll")] static extern int CreateBindCtx(int reserved, out IBindCtx context);

  // The automation object of the Visual Studio of this process id, or null if it is not registered (yet).
  public static object FindDte(int processId) {
    IRunningObjectTable table;
    IBindCtx context;
    IEnumMoniker monikers;
    GetRunningObjectTable(0, out table);
    CreateBindCtx(0, out context);
    table.EnumRunning(out monikers);
    var moniker = new IMoniker[1];
    while (monikers.Next(1, moniker, IntPtr.Zero) == 0) {
      string name;
      moniker[0].GetDisplayName(context, null, out name);
      if (name.StartsWith("!VisualStudio.DTE.") && name.EndsWith(":" + processId)) {
        object dte;
        table.GetObject(moniker[0], out dte);
        return dte;
      }
    }
    return null;
  }
}
'@

# Calls 'Action' until it returns a value, at most 'Seconds'. Its exceptions are retried too.
function Wait-Value([string]$What, [int]$Seconds, [scriptblock]$Action) {
  $deadline = (Get-Date).AddSeconds($Seconds)
  $lastError = ''
  while ((Get-Date) -lt $deadline) {
    try {
      $value = & $Action
      if ($value) { return $value }
    } catch {
      $lastError = ": $($_.Exception.Message)"
    }
    Start-Sleep -Milliseconds 200
  }
  throw "Timeout after $Seconds s waiting for $What$lastError"
}

# Solution debugging an existing executable: the automation model does not open the executable itself.
function New-ExecutableSolution([string]$Exe) {
  $project = '{6E4C9B7A-1D2F-4A53-9C55-3B0A5D1E7F21}'
  $path = "$Exe.sln"
  @"

Microsoft Visual Studio Solution File, Format Version 12.00
# Visual Studio Version 17
MinimumVisualStudioVersion = 10.0.40219.1
Project("{911E67C6-3D85-4FCE-B560-20A9C3E3FF48}") = "natvis_test", "$Exe", "$project"
	ProjectSection(DebuggerProjectSystem) = preProject
		PortSupplier = 00000000-0000-0000-0000-000000000000
		Executable = $Exe
		RemoteMachine = $env:COMPUTERNAME
		StartingDirectory = $(Split-Path $Exe)
		Environment = Default
		LaunchingEngine = 00000000-0000-0000-0000-000000000000
		UseLegacyDebugEngines = No
		LaunchSQLEngine = No
		AttachLaunchAction = No
		IORedirection = Auto
	EndProjectSection
EndProject
Global
	GlobalSection(SolutionConfigurationPlatforms) = preSolution
		Debug|x64 = Debug|x64
	EndGlobalSection
	GlobalSection(ProjectConfigurationPlatforms) = postSolution
		$project.Debug|x64.ActiveCfg = Debug
	EndGlobalSection
EndGlobal
"@ | Out-File -Encoding utf8 $path
  $path
}

function Get-Expression([string]$Name) {
  $expression = $dte.Debugger.GetExpression($Name, $true, 30000)
  if (-not $expression.IsValidValue) { throw "$Name cannot be evaluated: $($expression.Value)" }
  $expression
}

function Get-Child($Expression, [string]$Name) {
  foreach ($child in $Expression.DataMembers) {
    if ($child.Name -eq $Name) { return $child }
  }
  throw "$($Expression.Name) has no child $Name"
}

# In the format of $expected.
function Format-Expression($Expression) {
  $value = $Expression.Value -replace " '.*'$", ''
  # A string is displayed as such, its elements are its characters
  if ($value -notmatch '^\{ size=') { return $value }
  $elements = @(foreach ($child in $Expression.DataMembers) {
      if ($child.Name -match '^\[\d+\]$') { $child.Value -replace " '.*'$", '' }
    })
  if ($value -match ', flat \}$') { [Array]::Sort($elements, [StringComparer]::Ordinal) }
  if ($elements.Count -eq 0) { $value } else { "$value [$($elements -join ', ')]" }
}

$failures = New-Object Collections.ArrayList

function Assert-Equal([string]$What, $Actual, $Expected) {
  if ("$Actual" -cne "$Expected") {
    [void]$failures.Add("Mismatch for ${What}:`n  expected: $Expected`n  actual:   $Actual")
  }
}

# Tables of several thousands of elements: their number, and the key and mapped value of one element out of 20. Not all
# of them, which is slow, nor their display strings: after about 200 elements, the debugger leaves the ones of
# std::pair empty here, in a std::vector too.
function Test-LargeMap([string]$Name, [string]$Display, [int]$Size, [scriptblock]$IsElement) {
  $map = Get-Expression $Name
  Assert-Equal $Name $map.Value $Display
  $keys = New-Object 'Collections.Generic.HashSet[int]'
  $count = 0
  foreach ($child in $map.DataMembers) {
    if ($child.Name -notmatch '^\[\d+\]$') { continue }
    if ($count++ % 20 -ne 0) { continue }
    $key = [int](Get-Child $child 'first').Value
    $mapped = [int](Get-Child $child 'second').Value
    if (-not (& $IsElement $key $mapped)) { [void]$failures.Add("Unexpected element of ${Name}: $($child.Name) = ($key, $mapped)") }
    if (-not $keys.Add($key)) { [void]$failures.Add("Duplicate key of ${Name}: $key") }
  }
  Assert-Equal "the number of elements of $Name" $count $Size
}

$TestExe = (Resolve-Path $TestExe).ProviderPath
$watch = [Diagnostics.Stopwatch]::StartNew()
[RetryMessageFilter]::Register()
$process = Start-Process -PassThru $Devenv -ArgumentList '/rootSuffix AmcNatvisTest /Embedding'
try {
  # The first start, which creates the settings, is the longest one
  $dte = Wait-Value 'the start of Visual Studio' 240 {
    if ($process.HasExited) { throw "Visual Studio exited with code $($process.ExitCode)" }
    [RunningObjects]::FindDte($process.Id)
  }
  $solution = New-ExecutableSolution $TestExe
  [void](Wait-Value "the opening of $solution" 60 { $dte.Solution.Open($solution); $dte.Solution.IsOpen })
  Write-Host "Visual Studio $($dte.Version) started in $([int]$watch.Elapsed.TotalSeconds) s"

  [void]$dte.Debugger.Breakpoints.Add('amc_gdb_test_breakpoint')
  $dte.Debugger.Go($false)
  $dbgBreakMode = 2
  [void](Wait-Value 'the breakpoint' 60 { $dte.Debugger.CurrentMode -eq $dbgBreakMode })
  # On a slow machine, the thread or its frames can be null although the break mode is reported
  $dte.Debugger.CurrentStackFrame = Wait-Value 'the frame of main' 120 {
    $functions = @()
    foreach ($frame in $dte.Debugger.CurrentThread.StackFrames) {
      if ($frame.FunctionName -eq 'main') { return $frame }
      $functions += $frame.FunctionName
    }
    throw "mode $($dte.Debugger.CurrentMode), break reason $($dte.Debugger.LastBreakReason), frames [$($functions -join ', ')]"
  }
  Assert-Equal 'the frame of the variables' $dte.Debugger.CurrentStackFrame.FunctionName 'main'

  foreach ($name in $expected.Keys) {
    Assert-Equal $name (Format-Expression (Get-Expression $name)) $expected[$name]
  }
  foreach ($name in $expectedBucketCounts.Keys) {
    Assert-Equal "the bucket count of $name" (Get-Child (Get-Expression $name) '[bucket_count]').Value $expectedBucketCounts[$name]
  }
  Assert-Equal 'the nested map' (Format-Expression (Get-Child (Get-Expression 'itNestedMap') 'second')) '{ size=2, inline } [(10, 100), (20, 200)]'
  Assert-Equal 'the nested vector' (Format-Expression (Get-Child (Get-Expression 'nestedVector') '[0]')) '{ size=2, capacity=2, inline } [1, 2]'

  # More than 256 groups, and more than 4096 occupancy bytes, half of them being holes.
  Test-LargeMap 'flatMapMultiChunk' '{ size=3500, flat }' 3500 { param($k, $v) $k -ge 0 -and $k -lt 3500 -and $v -eq 2 * $k }
  Test-LargeMap 'denseMapMultiChunk' '{ size=2250, dense }' 2250 { param($k, $v) $k -gt 0 -and $k -lt 4500 -and $k % 2 -eq 1 -and $v -eq $k + 1 }

  $dte.Debugger.Stop($true)
} catch {
  # Reported after the mismatches found before it
  [void]$failures.Add("$_ (line $($_.InvocationInfo.ScriptLineNumber))")
} finally {
  # Not closed by its automation model, as Visual Studio can install its pending updates when it is closed
  if (-not $process.HasExited) { Stop-Process -Id $process.Id -Force }
}

if ($failures.Count -ne 0) {
  Write-Host ($failures -join "`n")
  Write-Host "$($failures.Count) natvis checks failed."
  exit 1
}
Write-Host "All natvis checks passed, in $([int]$watch.Elapsed.TotalSeconds) s."
exit 0
