# Windows PowerShell 5.1. Downloads and extracts a fixed-release VNote utility beside vnote.exe.
# Dot-sourcing defines the helper functions; it never starts a download.
[CmdletBinding()]
param(
    [string]$Source,
    [string]$Util,
    [string]$InstallDir,
    [switch]$NoPause
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'

$script:VNoteUtilVersion = '1.0.0'
$script:VNoteUtilOrigins = @{
    github = @{
        ReleaseBaseUrl = 'https://github.com/vnotex/vnote-utils/releases/download/'
        Scheme = 'https'
        Port = 443
        Hosts = @('api.github.com', 'github.com', 'codeload.github.com')
        HostSuffixes = @('.githubusercontent.com')
        Accept = '*/*'
    }
    gitee = @{
        ReleaseBaseUrl = 'https://gitee.com/vnotex/vnote-utils/releases/download/'
        Scheme = 'https'
        Port = 443
        Hosts = @('gitee.com')
        HostSuffixes = @('.gitee.com')
        Accept = '*/*'
    }
}
$script:VNoteUtilPackages = @{
    wkhtmltopdf = @{
        Asset = 'wkhtmltox.zip'
        MaxBytes = [int64](256 * 1024 * 1024)
        MaxExtractedBytes = [int64](512 * 1024 * 1024)
        ExpectedFiles = @('wkhtmltox.dll', 'wkhtmltopdf.exe', 'wkhtmltoimage.exe')
        MainExecutable = 'wkhtmltopdf.exe'
    }
    pandoc = @{
        Asset = 'pandoc.zip'
        MaxBytes = [int64](256 * 1024 * 1024)
        MaxExtractedBytes = [int64](512 * 1024 * 1024)
        ExpectedFiles = @('pandoc.exe')
        MainExecutable = 'pandoc.exe'
    }
}
$script:VNoteUtilStageRoot = $null
# Tests may change these constants in a dot-sourced scope, never via CLI or environment.
$script:VNoteUtilRequestTimeoutMilliseconds = 30000
$script:VNoteUtilReadTimeoutMilliseconds = 30000
$script:VNoteUtilZipDeadlineMilliseconds = 1800000

function Assert-VNoteUtilInteger {
    param(
        [Parameter(Mandatory = $true)][AllowNull()]$Value,
        [Parameter(Mandatory = $true)][string]$Name,
        [int64]$Minimum = 0,
        [int64]$Maximum = [int64]::MaxValue
    )

    $isInteger = $Value -is [byte] -or $Value -is [sbyte] -or
        $Value -is [int16] -or $Value -is [uint16] -or
        $Value -is [int32] -or $Value -is [uint32] -or
        $Value -is [int64] -or $Value -is [uint64]
    if (-not $isInteger -or [decimal]$Value -lt [decimal]$Minimum -or
        [decimal]$Value -gt [decimal]$Maximum) {
        throw "'$Name' must be an integer between $Minimum and $Maximum."
    }
}

function Get-VNoteUtilUri {
    param([Parameter(Mandatory = $true)][AllowNull()]$Url)

    $uri = $null
    if ($Url -isnot [string] -or [string]::IsNullOrWhiteSpace($Url) -or
        $Url -match '[\s\\]' -or $Url -notmatch '\A[a-zA-Z][a-zA-Z0-9+.-]*://' -or
        -not [Uri]::TryCreate($Url, [UriKind]::Absolute, [ref]$uri) -or
        -not $uri.IsWellFormedOriginalString() -or [string]::IsNullOrEmpty($uri.Host)) {
        throw 'The utility download URL is empty or malformed.'
    }
    if ($uri.UserInfo.Length -ne 0 -or $Url -match '\A[^:]+://[^/?#]*@' -or
        $uri.Fragment.Length -ne 0) {
        throw 'Utility download URLs must not contain user information or fragments.'
    }
    return $uri
}

function Assert-VNoteUtilProductionUrl {
    param(
        [Parameter(Mandatory = $true)]$Url,
        [Parameter(Mandatory = $true)][ValidateSet('github', 'gitee')][string]$Source
    )

    $uri = Get-VNoteUtilUri -Url $Url
    if ($uri.Scheme -cne 'https' -or $uri.Port -ne 443) {
        throw 'Utility downloads require HTTPS on port 443.'
    }
    $hostName = $uri.DnsSafeHost.ToLowerInvariant()
    $allowed = if ($Source -eq 'github') {
        $hostName -in @('api.github.com', 'github.com', 'codeload.github.com') -or
            $hostName.EndsWith('.githubusercontent.com', [StringComparison]::Ordinal)
    }
    else {
        $hostName -eq 'gitee.com' -or $hostName.EndsWith('.gitee.com', [StringComparison]::Ordinal)
    }
    if (-not $allowed) {
        throw "Refusing a download outside the configured $Source source: $hostName"
    }
    return $uri
}

function Assert-VNoteUtilUrl {
    param(
        [Parameter(Mandatory = $true)]$Url,
        [Parameter(Mandatory = $true)][ValidateSet('github', 'gitee')][string]$Source
    )

    $uri = Get-VNoteUtilUri -Url $Url
    $origin = $script:VNoteUtilOrigins[$Source]
    $hostName = $uri.DnsSafeHost.ToLowerInvariant()
    $exactHost = $false
    foreach ($allowedHost in $origin.Hosts) {
        if ([string]::Equals($hostName, $allowedHost, [StringComparison]::OrdinalIgnoreCase)) {
            $exactHost = $true
            break
        }
    }
    $allowedHostName = $exactHost
    foreach ($suffix in $origin.HostSuffixes) {
        if ($hostName.EndsWith($suffix, [StringComparison]::OrdinalIgnoreCase)) {
            $allowedHostName = $true
            break
        }
    }
    if ($uri.Scheme -cne $origin.Scheme -or $uri.Port -ne $origin.Port -or -not $allowedHostName) {
        throw "Refusing an unexpected URL origin for the configured $Source source."
    }
    # Only a dot-sourced fixture table can nominate an exact loopback origin.
    # Changing the table can never weaken production remote-host/TLS policy.
    if (-not ($uri.IsLoopback -and $exactHost -and $uri.Scheme -in @('http', 'https'))) {
        $null = Assert-VNoteUtilProductionUrl -Url $Url -Source $Source
    }
    return $uri
}

function Get-VNoteUtilPackage {
    param([Parameter(Mandatory = $true)][string]$Util)

    if (-not $script:VNoteUtilPackages.ContainsKey($Util)) {
        throw "Unsupported utility package: $Util"
    }
    return $script:VNoteUtilPackages[$Util]
}

function Get-VNoteUtilDownloadUrl {
    param(
        [Parameter(Mandatory = $true)][ValidateSet('github', 'gitee')][string]$Source,
        [Parameter(Mandatory = $true)][string]$Util
    )

    $package = Get-VNoteUtilPackage -Util $Util
    $url = $script:VNoteUtilOrigins[$Source].ReleaseBaseUrl + 'v' + $script:VNoteUtilVersion + '/' + $package.Asset
    $null = Assert-VNoteUtilUrl -Url $url -Source $Source
    return $url
}

function Assert-VNoteUtilSafePath {
    param([Parameter(Mandatory = $true)][AllowEmptyString()][string]$Path)

    if ([string]::IsNullOrWhiteSpace($Path)) { throw 'Empty path in package.' }
    if ($Path.StartsWith('/') -or $Path.Contains('\')) {
        throw "Absolute or backslash path in package: $Path"
    }
    foreach ($segment in $Path.Split('/')) {
        if ($segment -eq '' -or $segment -eq '.' -or $segment -eq '..') {
            throw "Empty or relative path segment in package: $Path"
        }
        if ($segment.EndsWith('.') -or $segment.EndsWith(' ') -or $segment.StartsWith(' ')) {
            throw "Path segment aliases another Windows name: $Path"
        }
        if ($segment -match '[<>:"|?*\x00-\x1f]') {
            throw "Path segment contains a character Windows forbids: $Path"
        }
        $stem = ($segment -split '\.', 2)[0].TrimEnd(' ').ToUpperInvariant()
        if ($stem -match '^(CON|PRN|AUX|NUL|CLOCK\$|CONIN\$|CONOUT\$|(COM|LPT)[1-9\u00b9\u00b2\u00b3])$') {
            throw "Reserved Windows device name in package: $Path"
        }
    }
}

function Assert-VNoteUtilNoReparse {
    param([Parameter(Mandatory = $true)][string]$Path)

    $fullPath = [System.IO.Path]::GetFullPath($Path)
    if ($fullPath.StartsWith('\\?\') -or $fullPath.StartsWith('\\.\')) {
        throw "Device-namespace paths are not supported: $Path"
    }
    $root = [System.IO.Path]::GetPathRoot($fullPath)
    if ($fullPath.Length -gt $root.Length) { $fullPath = $fullPath.TrimEnd([char[]]'\/') }
    $ancestors = [System.Collections.Generic.List[string]]::new()
    $current = $fullPath
    while ($null -ne $current) {
        $ancestors.Add($current)
        if ([string]::Equals($current, $root, [System.StringComparison]::OrdinalIgnoreCase)) { break }
        $parent = [System.IO.Directory]::GetParent($current)
        if ($null -eq $parent) { break }
        $current = $parent.FullName
    }
    # Check from the volume root down, never looking through an unchecked ancestor.
    for ($index = $ancestors.Count - 1; $index -ge 0; --$index) {
        try {
            $attributes = [System.IO.File]::GetAttributes($ancestors[$index])
        } catch [System.IO.FileNotFoundException] {
            continue
        } catch [System.IO.DirectoryNotFoundException] {
            continue
        }
        if (($attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw "Reparse points are not supported: $($ancestors[$index])"
        }
    }
}

function Wait-VNoteUtilTask {
    param(
        [Parameter(Mandatory = $true)][Threading.Tasks.Task]$Task,
        [Parameter(Mandatory = $true)][int]$TimeoutMilliseconds
    )
    try { return $Task.Wait($TimeoutMilliseconds) }
    catch {
        # Report the real IO failure rather than AggregateException's wrapper.
        if ($Task.IsCompleted) { $null = $Task.GetAwaiter().GetResult() }
        throw
    }
}

function Receive-VNoteUtilFile {
    param(
        [Parameter(Mandatory = $true)]$Url,
        [Parameter(Mandatory = $true)][string]$Destination,
        [Parameter(Mandatory = $true)][ValidateSet('github', 'gitee')][string]$Source,
        [Parameter(Mandatory = $true)]$MaxBytes
    )

    Assert-VNoteUtilInteger -Value $MaxBytes -Name 'download byte limit' -Minimum 1 -Maximum 4294967296
    $uri = Assert-VNoteUtilUrl -Url $Url -Source $Source
    if ([string]::IsNullOrWhiteSpace($script:VNoteUtilStageRoot) -or
        -not [IO.Path]::IsPathRooted($script:VNoteUtilStageRoot) -or
        -not [IO.Path]::IsPathRooted($Destination)) {
        throw 'Download staging paths must be absolute paths in the private staging directory.'
    }
    $stageRoot = [IO.Path]::GetFullPath($script:VNoteUtilStageRoot).TrimEnd([char[]]@('\', '/'))
    $destinationPath = [IO.Path]::GetFullPath($Destination)
    $stagePrefix = $stageRoot + [IO.Path]::DirectorySeparatorChar
    if ($stageRoot.Length -le [IO.Path]::GetPathRoot($stageRoot).Length) {
        throw 'The private staging directory must not be a filesystem root.'
    }
    if (-not $destinationPath.StartsWith($stagePrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Refusing to write a download outside the private staging directory.'
    }
    Assert-VNoteUtilSafePath -Path ($destinationPath.Substring($stagePrefix.Length).Replace('\', '/'))
    Assert-VNoteUtilNoReparse -Path $stageRoot
    Assert-VNoteUtilNoReparse -Path $destinationPath
    if (-not [IO.Directory]::Exists($stageRoot) -or
        -not [IO.Directory]::Exists([IO.Path]::GetDirectoryName($destinationPath))) {
        throw 'The private download directory does not exist.'
    }

    $limit = [int64]$MaxBytes
    $deadline = $script:VNoteUtilZipDeadlineMilliseconds
    [Net.ServicePointManager]::SecurityProtocol =
        [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $request = $null
    $response = $null
    $inputStream = $null
    $outputStream = $null
    $created = $false
    $complete = $false
    try {
        # CreateNew ensures a failed request never removes an unrelated file.
        $outputStream = [IO.File]::Open($destinationPath, [IO.FileMode]::CreateNew,
            [IO.FileAccess]::Write, [IO.FileShare]::None)
        $created = $true
        Write-Host ("Downloading {0} from {1}..." -f [IO.Path]::GetFileName($destinationPath), $uri.Host)
        for ($hop = 0; $hop -le 5; ++$hop) {
            $uri = Assert-VNoteUtilUrl -Url $uri.AbsoluteUri -Source $Source
            $remaining = [int64]$deadline - $clock.ElapsedMilliseconds
            if ($remaining -le 0) { throw 'The utility download exceeded its overall deadline.' }
            $timeout = [int][Math]::Min($remaining, $script:VNoteUtilRequestTimeoutMilliseconds)
            $request = [Net.HttpWebRequest]::Create($uri)
            $request.Method = 'GET'
            $request.AllowAutoRedirect = $false
            $request.UserAgent = 'VNote-UtilDownloader'
            $request.Accept = $script:VNoteUtilOrigins[$Source].Accept
            $request.Timeout = $timeout
            $request.ReadWriteTimeout = $script:VNoteUtilReadTimeoutMilliseconds
            $request.AutomaticDecompression = [Net.DecompressionMethods]::None
            $request.CachePolicy = New-Object System.Net.Cache.RequestCachePolicy ([Net.Cache.RequestCacheLevel]::NoCacheNoStore)
            $pendingResponse = $request.GetResponseAsync()
            if (-not (Wait-VNoteUtilTask -Task $pendingResponse -TimeoutMilliseconds $timeout)) {
                $request.Abort()
                throw 'The download request timed out before response headers arrived.'
            }
            $response = [Net.HttpWebResponse]($pendingResponse.GetAwaiter().GetResult())

            $status = [int]$response.StatusCode
            if ($status -in @(301, 302, 303, 307, 308)) {
                if ($hop -eq 5) { throw 'The utility download exceeded five redirects.' }
                $location = $response.Headers['Location']
                if ([string]::IsNullOrWhiteSpace($location) -or $location -match '[\s\\]' -or
                    $location -match '\A(?:[^:]+:)?//[^/?#]*@') {
                    throw 'The download server returned an empty or malformed redirect.'
                }
                $nextUri = $null
                if (-not [Uri]::TryCreate($uri, $location, [ref]$nextUri)) {
                    throw 'The download server returned a malformed redirect.'
                }
                $uri = Assert-VNoteUtilUrl -Url $nextUri.AbsoluteUri -Source $Source
                $response.Close()
                $response = $null
                continue
            }
            if ($status -ne 200) { throw "The download server returned unexpected HTTP status $status." }
            if ($response.ContentLength -gt $limit) {
                throw 'The download exceeds its permitted byte limit.'
            }
            $expectedTotal = if ($response.ContentLength -gt 0) { $response.ContentLength } else { $limit }
            $inputStream = $response.GetResponseStream()
            $buffer = New-Object byte[] 65536
            $received = [int64]0
            $lastProgress = [int64]-1000
            while ($true) {
                $remaining = [int64]$deadline - $clock.ElapsedMilliseconds
                if ($remaining -le 0) { throw 'The utility download exceeded its overall deadline.' }
                $timeout = [int][Math]::Min($remaining, $script:VNoteUtilReadTimeoutMilliseconds)
                $pendingRead = $inputStream.ReadAsync($buffer, 0, $buffer.Length)
                if (-not (Wait-VNoteUtilTask -Task $pendingRead -TimeoutMilliseconds $timeout)) {
                    $request.Abort()
                    throw 'The utility download stalled or exceeded its overall deadline.'
                }
                $count = $pendingRead.GetAwaiter().GetResult()
                if ($clock.ElapsedMilliseconds -ge $deadline) {
                    throw 'The utility download exceeded its overall deadline.'
                }
                if ($count -eq 0) { break }
                if ($count -gt $limit - $received) {
                    $request.Abort()
                    throw 'The utility download exceeded its permitted byte limit.'
                }
                $outputStream.Write($buffer, 0, $count)
                $received += $count
                if ($clock.ElapsedMilliseconds - $lastProgress -ge 250) {
                    $lastProgress = $clock.ElapsedMilliseconds
                    $statusText = if ($response.ContentLength -gt 0) {
                        "{0:N1} MB / {1:N1} MB" -f ($received / 1MB), ($response.ContentLength / 1MB)
                    } else {
                        "{0:N1} MB received" -f ($received / 1MB)
                    }
                    Write-Progress -Id 1 -Activity "Downloading $([IO.Path]::GetFileName($destinationPath))" `
                        -Status $statusText `
                        -PercentComplete ([int][Math]::Min(100, 100.0 * $received / $expectedTotal))
                }
            }
            if ($received -le 0) {
                throw 'The utility download returned an empty file.'
            }
            if ($response.ContentLength -ge 0 -and $received -ne $response.ContentLength) {
                throw 'The utility download ended before the expected byte count was received.'
            }
            $outputStream.Flush()
            $complete = $true
            return
        }
        throw 'The utility download exceeded five redirects.'
    }
    finally {
        Write-Progress -Id 1 -Activity 'Downloading' -Completed
        if ($null -ne $inputStream) { $inputStream.Dispose() }
        if ($null -ne $response) { $response.Close() }
        if ($null -ne $request) { $request.Abort() }
        if ($null -ne $outputStream) { $outputStream.Dispose() }
        if ($created -and -not $complete -and [IO.File]::Exists($destinationPath)) {
            try { [IO.File]::Delete($destinationPath) } catch { }
        }
    }
}

function Get-VNoteUtilInstallRoot {
    param([Parameter(Mandatory = $true)][string]$InstallDir)

    if ([string]::IsNullOrWhiteSpace($InstallDir) -or -not [IO.Path]::IsPathRooted($InstallDir)) {
        throw "InstallDir must be an absolute path: $InstallDir"
    }
    $root = [IO.Path]::GetFullPath($InstallDir).TrimEnd([char[]]@('\', '/'))
    if ($root.Length -le [IO.Path]::GetPathRoot($root).Length) {
        throw "InstallDir must not be a filesystem root: $root"
    }
    Assert-VNoteUtilNoReparse -Path $root
    if (-not [IO.Directory]::Exists($root)) {
        throw "The VNote installation directory does not exist: $root"
    }
    $vnoteExe = Join-Path $root 'vnote.exe'
    Assert-VNoteUtilNoReparse -Path $vnoteExe
    if (-not [IO.File]::Exists($vnoteExe)) {
        throw "vnote.exe was not found in the installation directory: $root"
    }
    return $root
}

function Assert-VNoteUtilInstallWritable {
    param([Parameter(Mandatory = $true)][string]$InstallRoot)

    $probePath = Join-Path $InstallRoot ('.vnote-util-write-probe-' + [Guid]::NewGuid().ToString('N') + '.tmp')
    Assert-VNoteUtilNoReparse -Path $probePath
    $stream = $null
    $created = $false
    try {
        $stream = [IO.File]::Open($probePath, [IO.FileMode]::CreateNew,
            [IO.FileAccess]::Write, [IO.FileShare]::None)
        $created = $true
    } catch {
        throw "The VNote installation directory is not writable ($InstallRoot). Move VNote to a writable folder or download and extract the utility manually. $($_.Exception.Message)"
    } finally {
        if ($null -ne $stream) { $stream.Dispose() }
        if ($created -and [IO.File]::Exists($probePath)) {
            try { [IO.File]::Delete($probePath) } catch { }
        }
    }
}

function Expand-VNoteUtilArchive {
    param(
        [Parameter(Mandatory = $true)][string]$ArchivePath,
        [Parameter(Mandatory = $true)][string]$StageExtractDir,
        [Parameter(Mandatory = $true)][string]$InstallRoot,
        [Parameter(Mandatory = $true)]$Package
    )

    $archiveFullPath = [IO.Path]::GetFullPath($ArchivePath)
    $extractRoot = [IO.Path]::GetFullPath($StageExtractDir).TrimEnd([char[]]@('\', '/'))
    $extractPrefix = $extractRoot + [IO.Path]::DirectorySeparatorChar
    $installPrefix = $InstallRoot + [IO.Path]::DirectorySeparatorChar

    Assert-VNoteUtilNoReparse -Path $archiveFullPath
    Assert-VNoteUtilNoReparse -Path $extractRoot
    Assert-VNoteUtilNoReparse -Path $InstallRoot
    if (-not [IO.Directory]::Exists($extractRoot)) {
        throw 'The private extraction staging directory does not exist.'
    }
    if ([IO.Directory]::GetFileSystemEntries($extractRoot).Length -ne 0) {
        throw 'The private extraction staging directory must be empty.'
    }

    $expectedSet = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
    foreach ($expected in $Package.ExpectedFiles) {
        Assert-VNoteUtilSafePath -Path $expected
        [void]$expectedSet.Add($expected)
    }
    if ($expectedSet.Count -eq 0) {
        throw 'Utility package must declare at least one expected file.'
    }

    Add-Type -AssemblyName System.IO.Compression -ErrorAction Stop
    $archiveStream = $null
    $zip = $null
    try {
        $archiveStream = [IO.FileStream]::new($archiveFullPath, [IO.FileMode]::Open,
            [IO.FileAccess]::Read, [IO.FileShare]::Read)
        $zip = [IO.Compression.ZipArchive]::new($archiveStream, [IO.Compression.ZipArchiveMode]::Read, $true)
        $seenFiles = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
        $entriesToExtract = [System.Collections.Generic.List[object]]::new()
        [int64]$totalListedBytes = 0
        [int64]$maxExtracted = [int64]$Package.MaxExtractedBytes

        # Inspect every entry before extracting anything to disk.
        foreach ($entry in $zip.Entries) {
            $entryName = $entry.FullName
            $isDirectory = $entryName.EndsWith('/', [StringComparison]::Ordinal)
            $plainName = if ($isDirectory) { $entryName.Substring(0, $entryName.Length - 1) } else { $entryName }
            Assert-VNoteUtilSafePath -Path $plainName

            [int64]$attributes = [int64]$entry.ExternalAttributes -band 4294967295
            $unixType = ($attributes -shr 16) -band 61440
            if (($attributes -band 1024) -ne 0 -or $unixType -notin @(0, 16384, 32768)) {
                throw "The ZIP contains a link, reparse point, or special file: $entryName"
            }
            if ($isDirectory) {
                throw "The ZIP contains an unexpected directory entry: $entryName"
            }
            if (-not $expectedSet.Contains($plainName)) {
                throw "The ZIP contains an unexpected entry: $entryName"
            }
            if (-not $seenFiles.Add($plainName)) {
                throw "The ZIP contains a duplicate entry: $entryName"
            }
            if ($entry.Length -lt 0 -or $entry.Length -gt $maxExtracted - $totalListedBytes) {
                throw 'The ZIP uncompressed size exceeds the permitted limit.'
            }
            $totalListedBytes += $entry.Length
            $entriesToExtract.Add([pscustomobject]@{
                Entry = $entry
                RelativePath = $plainName
            })
        }

        foreach ($expected in $Package.ExpectedFiles) {
            if (-not $seenFiles.Contains($expected)) {
                throw "The ZIP is missing required file: $expected"
            }
        }

        # Extract into private staging first so a corrupt stream cannot leave partial files in InstallRoot.
        [int64]$writtenTotal = 0
        $extractedFiles = [System.Collections.Generic.List[string]]::new()
        foreach ($item in $entriesToExtract) {
            $relativeWin = $item.RelativePath.Replace('/', '\')
            $stageDest = [IO.Path]::GetFullPath([IO.Path]::Combine($extractRoot, $relativeWin))
            if (-not $stageDest.StartsWith($extractPrefix, [StringComparison]::OrdinalIgnoreCase)) {
                throw "Extracted path escapes staging directory: $($item.RelativePath)"
            }
            $stageParent = [IO.Path]::GetDirectoryName($stageDest)
            if (-not [IO.Directory]::Exists($stageParent)) {
                $null = [IO.Directory]::CreateDirectory($stageParent)
            }
            Assert-VNoteUtilNoReparse -Path $stageDest

            $entryStream = $null
            $fileStream = $null
            try {
                $entryStream = $item.Entry.Open()
                $fileStream = [IO.File]::Open($stageDest, [IO.FileMode]::CreateNew,
                    [IO.FileAccess]::Write, [IO.FileShare]::None)
                $buffer = New-Object byte[] 65536
                while ($true) {
                    $readCount = $entryStream.Read($buffer, 0, $buffer.Length)
                    if ($readCount -eq 0) { break }
                    if ($readCount -gt $maxExtracted - $writtenTotal) {
                        throw 'The extracted payload exceeded the permitted byte limit.'
                    }
                    $fileStream.Write($buffer, 0, $readCount)
                    $writtenTotal += $readCount
                }
                $fileStream.Flush()
            } finally {
                if ($null -ne $fileStream) { $fileStream.Dispose() }
                if ($null -ne $entryStream) { $entryStream.Dispose() }
            }
            $extractedFiles.Add($item.RelativePath)
        }

        # Stage complete files on the destination volume first, then swap atomically with rollback.
        Write-Host ("Extracting {0} file(s) to {1}..." -f $extractedFiles.Count, $InstallRoot)
        $publishId = [Guid]::NewGuid().ToString('N')
        $publishStage = Join-Path $InstallRoot ('.vnote-util-stage-' + $publishId)
        $publishBackup = Join-Path $InstallRoot ('.vnote-util-bak-' + $publishId)
        Assert-VNoteUtilNoReparse -Path $publishStage
        Assert-VNoteUtilNoReparse -Path $publishBackup
        $null = [IO.Directory]::CreateDirectory($publishStage)
        $null = [IO.Directory]::CreateDirectory($publishBackup)
        $publishedTargets = [System.Collections.Generic.List[string]]::new()
        $backedUpFiles = [System.Collections.Generic.List[object]]::new()
        $publishSucceeded = $false
        $rollbackFailed = $false
        try {
            foreach ($relative in $extractedFiles) {
                $relativeWin = $relative.Replace('/', '\')
                $sourceFile = [IO.Path]::Combine($extractRoot, $relativeWin)
                $stagedFile = [IO.Path]::GetFullPath([IO.Path]::Combine($publishStage, $relativeWin))
                $stagedParent = [IO.Path]::GetDirectoryName($stagedFile)
                if (-not [IO.Directory]::Exists($stagedParent)) {
                    $null = [IO.Directory]::CreateDirectory($stagedParent)
                }
                Assert-VNoteUtilNoReparse -Path $sourceFile
                Assert-VNoteUtilNoReparse -Path $stagedFile
                [IO.File]::Copy($sourceFile, $stagedFile, $false)
            }

            foreach ($relative in $extractedFiles) {
                $relativeWin = $relative.Replace('/', '\')
                $stagedFile = [IO.Path]::GetFullPath([IO.Path]::Combine($publishStage, $relativeWin))
                $backupFile = [IO.Path]::GetFullPath([IO.Path]::Combine($publishBackup, $relativeWin))
                $targetFile = [IO.Path]::GetFullPath([IO.Path]::Combine($InstallRoot, $relativeWin))
                if (-not $targetFile.StartsWith($installPrefix, [StringComparison]::OrdinalIgnoreCase)) {
                    throw "Target path escapes installation directory: $relative"
                }
                $targetParent = [IO.Path]::GetDirectoryName($targetFile)
                if (-not [IO.Directory]::Exists($targetParent)) {
                    $null = [IO.Directory]::CreateDirectory($targetParent)
                }
                Assert-VNoteUtilNoReparse -Path $targetFile
                if ([IO.File]::Exists($targetFile)) {
                    $backupParent = [IO.Path]::GetDirectoryName($backupFile)
                    if (-not [IO.Directory]::Exists($backupParent)) {
                        $null = [IO.Directory]::CreateDirectory($backupParent)
                    }
                    [IO.File]::Move($targetFile, $backupFile)
                    $backedUpFiles.Add([pscustomobject]@{ Target = $targetFile; Backup = $backupFile })
                }
                [IO.File]::Move($stagedFile, $targetFile)
                $publishedTargets.Add($targetFile)
                Write-Host "  -> $targetFile"
            }
            $publishSucceeded = $true
        } catch {
            $publishError = $_
            $rollbackErrors = [System.Collections.Generic.List[string]]::new()
            for ($idx = $publishedTargets.Count - 1; $idx -ge 0; --$idx) {
                $published = $publishedTargets[$idx]
                try {
                    if ([IO.File]::Exists($published)) { [IO.File]::Delete($published) }
                } catch {
                    $rollbackFailed = $true
                    $rollbackErrors.Add("delete ${published}: $($_.Exception.Message)")
                }
            }
            for ($idx = $backedUpFiles.Count - 1; $idx -ge 0; --$idx) {
                $record = $backedUpFiles[$idx]
                try {
                    if ([IO.File]::Exists($record.Backup)) {
                        if ([IO.File]::Exists($record.Target)) {
                            $rollbackFailed = $true
                            $rollbackErrors.Add("restore $($record.Target): target still exists")
                        } else {
                            [IO.File]::Move($record.Backup, $record.Target)
                        }
                    }
                } catch {
                    $rollbackFailed = $true
                    $rollbackErrors.Add("restore $($record.Target): $($_.Exception.Message)")
                }
            }
            if ($rollbackFailed) {
                throw "Publication failed ($($publishError.Exception.Message)) and automatic rollback was incomplete ($($rollbackErrors -join '; ')). Original files are preserved in: $publishBackup"
            }
            throw $publishError
        } finally {
            if ([IO.Directory]::Exists($publishStage)) {
                try { Remove-VNoteUtilStageTree -Path $publishStage } catch { }
            }
            if (($publishSucceeded -or -not $rollbackFailed) -and [IO.Directory]::Exists($publishBackup)) {
                try { Remove-VNoteUtilStageTree -Path $publishBackup } catch { }
            }
        }
    } finally {
        if ($null -ne $zip) { $zip.Dispose() }
        if ($null -ne $archiveStream) { $archiveStream.Dispose() }
    }
}

function Enter-VNoteUtilMutex {
    param(
        [Parameter(Mandatory = $true)][string]$InstallRoot,
        [Parameter(Mandatory = $true)][string]$Util
    )

    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $keyBytes = [System.Text.Encoding]::UTF8.GetBytes(($InstallRoot.ToLowerInvariant() + '|' + $Util.ToLowerInvariant()))
        $hashHex = ([BitConverter]::ToString($sha.ComputeHash($keyBytes))).Replace('-', '').Substring(0, 24)
    } finally {
        $sha.Dispose()
    }
    $mutexName = "Local\VNoteUtilDownload-$hashHex"
    $mutex = New-Object System.Threading.Mutex($false, $mutexName)
    $acquired = $false
    try {
        $acquired = $mutex.WaitOne(0)
    } catch [System.Threading.AbandonedMutexException] {
        $acquired = $true
    }
    if (-not $acquired) {
        $mutex.Dispose()
        throw "Another VNote $Util download is already running for this installation."
    }
    return $mutex
}

function Remove-VNoteUtilStageTree {
    param([Parameter(Mandatory = $true)][string]$Path)

    if (-not [IO.Directory]::Exists($Path)) { return }
    Assert-VNoteUtilNoReparse -Path $Path
    [IO.Directory]::Delete($Path, $true)
}

function Invoke-VNoteUtilDownload {
    param(
        [Parameter(Mandatory = $true)][ValidateSet('github', 'gitee')][string]$Source,
        [Parameter(Mandatory = $true)][string]$Util,
        [Parameter(Mandatory = $true)][string]$InstallDir
    )

    $package = Get-VNoteUtilPackage -Util $Util
    $installRoot = Get-VNoteUtilInstallRoot -InstallDir $InstallDir
    Assert-VNoteUtilInstallWritable -InstallRoot $installRoot
    $url = Get-VNoteUtilDownloadUrl -Source $Source -Util $Util

    $mutex = Enter-VNoteUtilMutex -InstallRoot $installRoot -Util $Util
    $stageRoot = Join-Path ([IO.Path]::GetTempPath()) ('vnote-util-' + [Guid]::NewGuid().ToString('N'))
    $previousStageRoot = $script:VNoteUtilStageRoot
    try {
        $null = [IO.Directory]::CreateDirectory($stageRoot)
        $script:VNoteUtilStageRoot = $stageRoot
        $extractDir = Join-Path $stageRoot 'extracted'
        $null = [IO.Directory]::CreateDirectory($extractDir)
        $archivePath = Join-Path $stageRoot $package.Asset

        Write-Host "Source: $Source"
        Write-Host "Utility: $Util (v$($script:VNoteUtilVersion))"
        Write-Host "Install directory: $installRoot"

        Receive-VNoteUtilFile -Url $url -Destination $archivePath -Source $Source -MaxBytes $package.MaxBytes
        Expand-VNoteUtilArchive -ArchivePath $archivePath -StageExtractDir $extractDir `
            -InstallRoot $installRoot -Package $package

        $mainExe = Join-Path $installRoot $package.MainExecutable
        Write-Host "Successfully installed $Util to $mainExe" -ForegroundColor Green
        return 0
    } finally {
        $script:VNoteUtilStageRoot = $previousStageRoot
        try { Remove-VNoteUtilStageTree -Path $stageRoot }
        catch { Write-Warning "Could not clean up temporary directory $stageRoot : $($_.Exception.Message)" }
        if ($null -ne $mutex) {
            try { $mutex.ReleaseMutex() } catch { }
            $mutex.Dispose()
        }
    }
}

# Binding is optional only while dot-sourcing. The deployed -File entry requires
# every named argument and never discovers an installation or configuration itself.
if ($MyInvocation.InvocationName -ne '.') {
    try {
        foreach ($required in @('Source', 'Util', 'InstallDir')) {
            if (-not $PSBoundParameters.ContainsKey($required) -or
                [string]::IsNullOrWhiteSpace([string]$PSBoundParameters[$required])) {
                throw "Missing required parameter: -$required"
            }
        }
        $normalizedSource = $Source.Trim().ToLowerInvariant()
        if ($normalizedSource -notin @('github', 'gitee')) {
            throw "Invalid -Source '$Source'. Expected 'github' or 'gitee'."
        }
        $normalizedUtil = $Util.Trim().ToLowerInvariant()
        $exitCode = Invoke-VNoteUtilDownload -Source $normalizedSource -Util $normalizedUtil -InstallDir $InstallDir
        exit $exitCode
    } catch {
        Write-Host "Failed to download utility: $($_.Exception.Message)" -ForegroundColor Red
        if (-not $NoPause) {
            try {
                if (-not [Console]::IsInputRedirected) {
                    $null = Read-Host 'Press Enter to close this window / 按回车键关闭此窗口'
                }
            } catch { }
        }
        exit 1
    }
}
