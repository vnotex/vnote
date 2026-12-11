# Windows PowerShell 5.1 end-to-end tests for scripts/download-vnote-util.ps1.
Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'

$script:UtilScript = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../download-vnote-util.ps1'))
if (-not [IO.File]::Exists($script:UtilScript)) {
    throw "Script not found: $script:UtilScript"
}

. $script:UtilScript

function Assert-True {
    param(
        [bool]$Condition,
        [string]$Message
    )
    if (-not $Condition) {
        throw "Assertion failed: $Message"
    }
}

function Assert-Throws {
    param(
        [scriptblock]$Action,
        [string]$ExpectedPattern,
        [string]$Message
    )
    $threw = $false
    try {
        & $Action
    } catch {
        $threw = $true
        if ($ExpectedPattern -and $_.Exception.Message -notmatch $ExpectedPattern) {
            throw "Assertion failed ($Message): expected error matching '$ExpectedPattern', got '$($_.Exception.Message)'"
        }
    }
    if (-not $threw) {
        throw "Assertion failed ($Message): expected an exception but none was thrown."
    }
}

function New-TestZip {
    param(
        [string]$Path,
        [System.Collections.IDictionary]$Entries
    )
    Add-Type -AssemblyName System.IO.Compression -ErrorAction Stop
    $stream = [IO.File]::Open($Path, [IO.FileMode]::Create, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try {
        $zip = [IO.Compression.ZipArchive]::new($stream, [IO.Compression.ZipArchiveMode]::Create, $true)
        try {
            foreach ($key in $Entries.Keys) {
                $entry = $zip.CreateEntry($key)
                $entryStream = $entry.Open()
                try {
                    $bytes = [Text.Encoding]::UTF8.GetBytes([string]$Entries[$key])
                    $entryStream.Write($bytes, 0, $bytes.Length)
                } finally {
                    $entryStream.Dispose()
                }
            }
        } finally {
            $zip.Dispose()
        }
    } finally {
        $stream.Dispose()
    }
}

function Get-FreeTcpPort {
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $listener.Start()
    try {
        return ([Net.IPEndPoint]$listener.LocalEndpoint).Port
    } finally {
        $listener.Stop()
    }
}

function Start-FixtureServer {
    param(
        [int]$Port,
        [hashtable]$Routes
    )
    $runspace = [RunspaceFactory]::CreateRunspace()
    $runspace.Open()
    $ps = [PowerShell]::Create()
    $ps.Runspace = $runspace
    $listener = [Net.HttpListener]::new()
    $prefix = "http://127.0.0.1:$Port/"
    $listener.Prefixes.Add($prefix)
    $listener.Start()

    $null = $ps.AddScript({
        param($HttpListener, $RouteTable)
        while ($HttpListener.IsListening) {
            try {
                $context = $HttpListener.GetContext()
            } catch {
                break
            }
            try {
                $path = $context.Request.Url.AbsolutePath
                $response = $context.Response
                if ($RouteTable.ContainsKey($path)) {
                    $route = $RouteTable[$path]
                    $response.StatusCode = [int]$route.Status
                    if ($route.ContainsKey('Location')) {
                        $response.AddHeader('Location', [string]$route.Location)
                    }
                    if ($route.ContainsKey('FilePath')) {
                        $bytes = [IO.File]::ReadAllBytes([string]$route.FilePath)
                        $response.ContentLength64 = $bytes.Length
                        $response.OutputStream.Write($bytes, 0, $bytes.Length)
                    } else {
                        $response.ContentLength64 = 0
                    }
                } else {
                    $response.StatusCode = 404
                    $response.ContentLength64 = 0
                }
                $response.OutputStream.Close()
            } catch {
            }
        }
    }).AddArgument($listener).AddArgument($Routes)
    $handle = $ps.BeginInvoke()
    return [pscustomobject]@{
        Listener = $listener
        PowerShell = $ps
        Runspace = $runspace
        Handle = $handle
    }
}

function Stop-FixtureServer {
    param($Server)
    if ($null -eq $Server) { return }
    try { $Server.Listener.Stop() } catch { }
    try { $Server.Listener.Close() } catch { }
    try { $null = $Server.PowerShell.EndInvoke($Server.Handle) } catch { }
    try { $Server.PowerShell.Dispose() } catch { }
    try { $Server.Runspace.Close() } catch { }
    try { $Server.Runspace.Dispose() } catch { }
}

$tempRoot = Join-Path ([IO.Path]::GetTempPath()) ('vnote-util-test-' + [Guid]::NewGuid().ToString('N'))
$null = [IO.Directory]::CreateDirectory($tempRoot)
$server = $null
$readonlyDir = $null
try {
    # 1. Production URLs and origin validation.
    $ghUrl = Get-VNoteUtilDownloadUrl -Source 'github' -Util 'wkhtmltopdf'
    Assert-True ($ghUrl -ceq 'https://github.com/vnotex/vnote-utils/releases/download/v1.0.0/wkhtmltox.zip') "GitHub URL: $ghUrl"
    $geUrl = Get-VNoteUtilDownloadUrl -Source 'gitee' -Util 'wkhtmltopdf'
    Assert-True ($geUrl -ceq 'https://gitee.com/vnotex/vnote-utils/releases/download/v1.0.0/wkhtmltox.zip') "Gitee URL: $geUrl"
    $ghPandocUrl = Get-VNoteUtilDownloadUrl -Source 'github' -Util 'pandoc'
    Assert-True ($ghPandocUrl -ceq 'https://github.com/vnotex/vnote-utils/releases/download/v1.0.0/pandoc.zip') "GitHub Pandoc URL: $ghPandocUrl"
    $gePandocUrl = Get-VNoteUtilDownloadUrl -Source 'gitee' -Util 'pandoc'
    Assert-True ($gePandocUrl -ceq 'https://gitee.com/vnotex/vnote-utils/releases/download/v1.0.0/pandoc.zip') "Gitee Pandoc URL: $gePandocUrl"

    $null = Assert-VNoteUtilProductionUrl -Url 'https://objects.githubusercontent.com/file.zip' -Source 'github'
    $null = Assert-VNoteUtilProductionUrl -Url 'https://files.gitee.com/file.zip' -Source 'gitee'

    Assert-Throws { Assert-VNoteUtilProductionUrl -Url 'https://gitee.com/vnotex/vnote-utils/releases/download/v1.0.0/wkhtmltox.zip' -Source 'github' } 'outside the configured github' 'cross-source gitee on github'
    Assert-Throws { Assert-VNoteUtilProductionUrl -Url 'https://github.com/vnotex/vnote-utils/releases/download/v1.0.0/wkhtmltox.zip' -Source 'gitee' } 'outside the configured gitee' 'cross-source github on gitee'
    Assert-Throws { Assert-VNoteUtilProductionUrl -Url 'http://github.com/vnotex/vnote-utils/releases/download/v1.0.0/wkhtmltox.zip' -Source 'github' } 'HTTPS on port 443' 'http rejected'
    Assert-Throws { Assert-VNoteUtilProductionUrl -Url 'https://user@github.com/vnotex/vnote-utils/releases/download/v1.0.0/wkhtmltox.zip' -Source 'github' } 'user information' 'userinfo rejected'
    Assert-Throws { Get-VNoteUtilDownloadUrl -Source 'github' -Util 'unknown' } 'Unsupported utility' 'unknown util rejected'

    # 2. Build fixture ZIPs.
    $goodZip = Join-Path $tempRoot 'good.zip'
    New-TestZip -Path $goodZip -Entries ([ordered]@{
        'wkhtmltox.dll' = 'dll-bytes'
        'wkhtmltopdf.exe' = 'pdf-exe-bytes'
        'wkhtmltoimage.exe' = 'img-exe-bytes'
    })
    $pandocZip = Join-Path $tempRoot 'pandoc.zip'
    New-TestZip -Path $pandocZip -Entries ([ordered]@{
        'pandoc.exe' = 'pandoc-exe-bytes'
    })
    $missingZip = Join-Path $tempRoot 'missing.zip'
    New-TestZip -Path $missingZip -Entries @{
        'wkhtmltox.dll' = 'dll-bytes'
        'wkhtmltopdf.exe' = 'pdf-exe-bytes'
    }
    $extraZip = Join-Path $tempRoot 'extra.zip'
    New-TestZip -Path $extraZip -Entries @{
        'wkhtmltox.dll' = 'dll-bytes'
        'wkhtmltopdf.exe' = 'pdf-exe-bytes'
        'wkhtmltoimage.exe' = 'img-exe-bytes'
        'vnote.exe' = 'evil-overwrite'
    }
    $slipZip = Join-Path $tempRoot 'slip.zip'
    New-TestZip -Path $slipZip -Entries @{
        'wkhtmltox.dll' = 'dll-bytes'
        'wkhtmltopdf.exe' = 'pdf-exe-bytes'
        'wkhtmltoimage.exe' = 'img-exe-bytes'
        '../escape.txt' = 'escape'
    }

    $port = Get-FreeTcpPort
    $routes = @{
        '/github/v1.0.0/wkhtmltox.zip' = @{ Status = 302; Location = '/cdn/wkhtmltox.zip' }
        '/cdn/wkhtmltox.zip' = @{ Status = 200; FilePath = $goodZip }
        '/gitee/v1.0.0/wkhtmltox.zip' = @{ Status = 200; FilePath = $goodZip }
        '/github/v1.0.0/pandoc.zip' = @{ Status = 200; FilePath = $pandocZip }
        '/gitee/v1.0.0/pandoc.zip' = @{ Status = 200; FilePath = $pandocZip }
        '/off-origin/v1.0.0/wkhtmltox.zip' = @{ Status = 302; Location = 'https://example.com/wkhtmltox.zip' }
        '/missing/v1.0.0/wkhtmltox.zip' = @{ Status = 200; FilePath = $missingZip }
        '/extra/v1.0.0/wkhtmltox.zip' = @{ Status = 200; FilePath = $extraZip }
        '/slip/v1.0.0/wkhtmltox.zip' = @{ Status = 200; FilePath = $slipZip }
    }
    $server = Start-FixtureServer -Port $port -Routes $routes

    $savedOrigins = $script:VNoteUtilOrigins
    try {
        # 3. Successful GitHub (with same-origin redirect) and Gitee installs.
        foreach ($sourceName in @('github', 'gitee')) {
            $script:VNoteUtilOrigins = @{
                github = @{
                    ReleaseBaseUrl = "http://127.0.0.1:$port/github/"
                    Scheme = 'http'
                    Port = $port
                    Hosts = @('127.0.0.1')
                    HostSuffixes = @()
                    Accept = '*/*'
                }
                gitee = @{
                    ReleaseBaseUrl = "http://127.0.0.1:$port/gitee/"
                    Scheme = 'http'
                    Port = $port
                    Hosts = @('127.0.0.1')
                    HostSuffixes = @()
                    Accept = '*/*'
                }
            }
            $installDir = Join-Path $tempRoot "install-$sourceName"
            $null = [IO.Directory]::CreateDirectory($installDir)
            [IO.File]::WriteAllText((Join-Path $installDir 'vnote.exe'), 'original-vnote')

            $rc = Invoke-VNoteUtilDownload -Source $sourceName -Util 'wkhtmltopdf' -InstallDir $installDir
            Assert-True ($rc -eq 0) "Install from $sourceName returned $rc"
            Assert-True ([IO.File]::ReadAllText((Join-Path $installDir 'vnote.exe')) -ceq 'original-vnote') 'vnote.exe preserved'
            Assert-True ([IO.File]::ReadAllText((Join-Path $installDir 'wkhtmltox.dll')) -ceq 'dll-bytes') 'wkhtmltox.dll extracted'
            Assert-True ([IO.File]::ReadAllText((Join-Path $installDir 'wkhtmltopdf.exe')) -ceq 'pdf-exe-bytes') 'wkhtmltopdf.exe extracted'
            Assert-True ([IO.File]::ReadAllText((Join-Path $installDir 'wkhtmltoimage.exe')) -ceq 'img-exe-bytes') 'wkhtmltoimage.exe extracted'

            $rcPandoc = Invoke-VNoteUtilDownload -Source $sourceName -Util 'pandoc' -InstallDir $installDir
            Assert-True ($rcPandoc -eq 0) "Pandoc install from $sourceName returned $rcPandoc"
            Assert-True ([IO.File]::ReadAllText((Join-Path $installDir 'pandoc.exe')) -ceq 'pandoc-exe-bytes') 'pandoc.exe extracted'
        }

        # 4. Off-origin redirect rejected.
        $badInstall = Join-Path $tempRoot 'install-bad'
        $null = [IO.Directory]::CreateDirectory($badInstall)
        [IO.File]::WriteAllText((Join-Path $badInstall 'vnote.exe'), 'original-vnote')
        $script:VNoteUtilOrigins.github.ReleaseBaseUrl = "http://127.0.0.1:$port/off-origin/"
        Assert-Throws { Invoke-VNoteUtilDownload -Source 'github' -Util 'wkhtmltopdf' -InstallDir $badInstall } 'unexpected URL origin' 'off-origin redirect'
        Assert-True (-not [IO.File]::Exists((Join-Path $badInstall 'wkhtmltopdf.exe'))) 'off-origin did not write files'

        # 5. Missing required file rejected without mutating install dir.
        $script:VNoteUtilOrigins.github.ReleaseBaseUrl = "http://127.0.0.1:$port/missing/"
        Assert-Throws { Invoke-VNoteUtilDownload -Source 'github' -Util 'wkhtmltopdf' -InstallDir $badInstall } 'missing required file' 'missing expected file'
        Assert-True (-not [IO.File]::Exists((Join-Path $badInstall 'wkhtmltopdf.exe'))) 'missing file did not write partial files'

        # 6. Unexpected extra file rejected without overwriting vnote.exe.
        $script:VNoteUtilOrigins.github.ReleaseBaseUrl = "http://127.0.0.1:$port/extra/"
        Assert-Throws { Invoke-VNoteUtilDownload -Source 'github' -Util 'wkhtmltopdf' -InstallDir $badInstall } 'unexpected entry' 'unexpected extra entry'
        Assert-True ([IO.File]::ReadAllText((Join-Path $badInstall 'vnote.exe')) -ceq 'original-vnote') 'vnote.exe untouched'
        Assert-True (-not [IO.File]::Exists((Join-Path $badInstall 'wkhtmltopdf.exe'))) 'extra entry did not write files'

        # 7. Zip-slip rejected.
        $script:VNoteUtilOrigins.github.ReleaseBaseUrl = "http://127.0.0.1:$port/slip/"
        Assert-Throws { Invoke-VNoteUtilDownload -Source 'github' -Util 'wkhtmltopdf' -InstallDir $badInstall } 'relative path segment' 'zip slip rejected'
        Assert-True (-not [IO.File]::Exists((Join-Path $tempRoot 'escape.txt'))) 'zip slip did not escape'

        # 8. Missing vnote.exe rejected.
        $noVNoteDir = Join-Path $tempRoot 'no-vnote'
        $null = [IO.Directory]::CreateDirectory($noVNoteDir)
        Assert-Throws { Invoke-VNoteUtilDownload -Source 'gitee' -Util 'wkhtmltopdf' -InstallDir $noVNoteDir } 'vnote\.exe was not found' 'missing vnote.exe'

        # 9. Read-only installation directory rejected without elevation or payload changes.
        $readonlyDir = Join-Path $tempRoot 'readonly-install'
        $null = [IO.Directory]::CreateDirectory($readonlyDir)
        [IO.File]::WriteAllText((Join-Path $readonlyDir 'vnote.exe'), 'original-vnote')
        $acl = [System.IO.Directory]::GetAccessControl($readonlyDir)
        $identity = [Security.Principal.WindowsIdentity]::GetCurrent().Name
        $inheritance = [Security.AccessControl.InheritanceFlags]::ContainerInherit -bor [Security.AccessControl.InheritanceFlags]::ObjectInherit
        $denyRule = New-Object Security.AccessControl.FileSystemAccessRule(
            $identity,
            [Security.AccessControl.FileSystemRights]::Write,
            $inheritance,
            [Security.AccessControl.PropagationFlags]::None,
            [Security.AccessControl.AccessControlType]::Deny)
        $acl.AddAccessRule($denyRule)
        [System.IO.Directory]::SetAccessControl($readonlyDir, $acl)
        $script:VNoteUtilOrigins.gitee.ReleaseBaseUrl = "http://127.0.0.1:$port/gitee/"
        Assert-Throws { Invoke-VNoteUtilDownload -Source 'gitee' -Util 'wkhtmltopdf' -InstallDir $readonlyDir } 'not writable' 'readonly install rejected'
        Assert-True (-not [IO.File]::Exists((Join-Path $readonlyDir 'wkhtmltopdf.exe'))) 'readonly install untouched'

        # 10. Failed publication over an existing installation rolls back all replaced files cleanly.
        $rollbackDir = Join-Path $tempRoot 'rollback-install'
        $null = [IO.Directory]::CreateDirectory($rollbackDir)
        [IO.File]::WriteAllText((Join-Path $rollbackDir 'vnote.exe'), 'original-vnote')
        [IO.File]::WriteAllText((Join-Path $rollbackDir 'wkhtmltox.dll'), 'old-dll')
        [IO.File]::WriteAllText((Join-Path $rollbackDir 'wkhtmltopdf.exe'), 'old-pdf')
        [IO.File]::WriteAllText((Join-Path $rollbackDir 'wkhtmltoimage.exe'), 'old-img')
        $lockStream = [IO.File]::Open((Join-Path $rollbackDir 'wkhtmltoimage.exe'), [IO.FileMode]::Open,
            [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
        try {
            Assert-Throws { Invoke-VNoteUtilDownload -Source 'gitee' -Util 'wkhtmltopdf' -InstallDir $rollbackDir } '.+' 'locked file aborts publication'
        } finally {
            $lockStream.Dispose()
        }
        Assert-True ([IO.File]::ReadAllText((Join-Path $rollbackDir 'wkhtmltox.dll')) -ceq 'old-dll') 'wkhtmltox.dll rolled back'
        Assert-True ([IO.File]::ReadAllText((Join-Path $rollbackDir 'wkhtmltopdf.exe')) -ceq 'old-pdf') 'wkhtmltopdf.exe rolled back'
        Assert-True ([IO.File]::ReadAllText((Join-Path $rollbackDir 'wkhtmltoimage.exe')) -ceq 'old-img') 'wkhtmltoimage.exe preserved'
        $leftoverStages = @([IO.Directory]::GetDirectories($rollbackDir, '.vnote-util-*'))
        Assert-True ($leftoverStages.Count -eq 0) 'rollback cleaned up staging and backup directories'
    } finally {
        $script:VNoteUtilOrigins = $savedOrigins
    }

    Write-Host 'All download-vnote-util.ps1 tests passed.' -ForegroundColor Green
    exit 0
} finally {
    Stop-FixtureServer -Server $server
    if ($null -ne $readonlyDir -and [IO.Directory]::Exists($readonlyDir)) {
        try {
            $acl = [System.IO.Directory]::GetAccessControl($readonlyDir)
            $identity = [Security.Principal.WindowsIdentity]::GetCurrent().Name
            $inheritance = [Security.AccessControl.InheritanceFlags]::ContainerInherit -bor [Security.AccessControl.InheritanceFlags]::ObjectInherit
            $denyRule = New-Object Security.AccessControl.FileSystemAccessRule(
                $identity,
                [Security.AccessControl.FileSystemRights]::Write,
                $inheritance,
                [Security.AccessControl.PropagationFlags]::None,
                [Security.AccessControl.AccessControlType]::Deny)
            $null = $acl.RemoveAccessRule($denyRule)
            [System.IO.Directory]::SetAccessControl($readonlyDir, $acl)
        } catch { }
    }
    if ([IO.Directory]::Exists($tempRoot)) {
        try { [IO.Directory]::Delete($tempRoot, $true) } catch { }
    }
}
