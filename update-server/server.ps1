# Servidor HTTP estático do auto-update do Video Player.
#
# Serve os arquivos desta pasta (latest.json, files\...exe) em
# http://localhost:8080/ - usando TcpListener puro, sem precisar de
# permissão de administrador.
#
# Uso: powershell -ExecutionPolicy Bypass -File server.ps1 [-Port 8080]

param([int]$Port = 8080)

$root = $PSScriptRoot
$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $Port)
try {
    $listener.Start()
} catch {
    Write-Host "Porta $Port já está em uso - o servidor já deve estar rodando. Saindo."
    exit 0
}
Write-Host "Servidor de atualização em http://localhost:$Port/ (Ctrl+C para parar)" -ForegroundColor Green
Write-Host "Raiz: $root"

try {
    while ($true) {
        $client = $listener.AcceptTcpClient()
        try {
            $stream = $client.GetStream()
            $reader = [System.IO.StreamReader]::new($stream, [System.Text.Encoding]::ASCII, $false, 1024, $true)

            $requestLine = $reader.ReadLine()
            if (-not $requestLine) { continue }
            # descarta os headers
            while (($line = $reader.ReadLine()) -ne $null -and $line -ne "") {}

            $parts = $requestLine.Split(' ')
            $method = $parts[0]
            $path = if ($parts.Length -gt 1) { $parts[1].TrimStart('/') } else { "" }
            if ([string]::IsNullOrEmpty($path)) { $path = "latest.json" }
            $path = ($path -split '\?')[0]
            Write-Host "[$(Get-Date -Format 'HH:mm:ss')] $method /$path"

            $full = [System.IO.Path]::GetFullPath((Join-Path $root $path))
            $rootFull = [System.IO.Path]::GetFullPath($root)
            $isSafe = $full.StartsWith($rootFull, [System.StringComparison]::OrdinalIgnoreCase)

            if ($method -ne "GET" -or -not $isSafe -or -not (Test-Path $full -PathType Leaf)) {
                $body = [System.Text.Encoding]::UTF8.GetBytes("404")
                $header = "HTTP/1.1 404 Not Found`r`nContent-Length: $($body.Length)`r`nConnection: close`r`n`r`n"
            } else {
                $body = [System.IO.File]::ReadAllBytes($full)
                Write-Host "[$(Get-Date -Format 'HH:mm:ss')]   -> $($body.Length) bytes"
                $type = switch ([System.IO.Path]::GetExtension($full)) {
                    ".json" { "application/json" }
                    ".msi"  { "application/x-msi" }
                    default { "application/octet-stream" }
                }
                $header = "HTTP/1.1 200 OK`r`nContent-Type: $type`r`nContent-Length: $($body.Length)`r`nConnection: close`r`n`r`n"
            }

            $headerBytes = [System.Text.Encoding]::ASCII.GetBytes($header)
            $stream.Write($headerBytes, 0, $headerBytes.Length)
            $stream.Write($body, 0, $body.Length)
            $stream.Flush()
        }
        finally {
            $client.Close()
        }
    }
}
finally {
    $listener.Stop()
}
