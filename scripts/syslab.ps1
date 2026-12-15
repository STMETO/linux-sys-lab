param(
  [ValidateSet("up", "enter", "down", "rebuild")]
  [string]$Action = "up"
)

$ErrorActionPreference = "Stop"
$RootDir = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Push-Location $RootDir

try {
  $composeArgs = @("-f", "docker-compose.yml")
  $hasKvm = $false
  try {
    wsl -e test -e /dev/kvm 2>$null
    if ($LASTEXITCODE -eq 0) { $hasKvm = $true }
  } catch {}

  if ($hasKvm) {
    $composeArgs += @("-f", "docker-compose.kvm.yml")
    Write-Host "[syslab] KVM acceleration enabled (/dev/kvm detected in WSL2)" -ForegroundColor Green
  } else {
    Write-Host "[syslab] /dev/kvm unavailable, falling back to TCG software mode" -ForegroundColor Yellow
  }

  switch ($Action) {
    "up" {
      docker compose @composeArgs up -d --build
      Write-Host "[syslab] Ready! Enter container with: .\scripts\syslab.ps1 enter" -ForegroundColor Cyan
    }
    "enter" {
      docker exec -it linux-sys-lab bash
    }
    "down" {
      docker compose @composeArgs down
    }
    "rebuild" {
      docker compose @composeArgs build --no-cache
    }
  }
} finally {
  Pop-Location
}
