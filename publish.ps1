param(
    [Parameter(Mandatory = $true)][string]$Token,
    [string]$Owner = 'buleng02',
    [string]$Repository = 'taskbar-outline',
    [string]$RemoteUrl = '',
    [switch]$SkipRelease
)

# 一键发布到 GitHub：创建仓库 → 推送 main → 打 Release 并上传安装包
# Token 需要 repo 权限（classic）或对目标仓库有 Contents/Administration 权限（fine-grained）。

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$headers = @{
    Authorization          = "Bearer $Token"
    Accept                 = 'application/vnd.github+json'
    'User-Agent'           = 'TaskbarOutline'
    'X-GitHub-Api-Version' = '2022-11-28'
}

if (-not $RemoteUrl) { $RemoteUrl = "https://github.com/$Owner/$Repository.git" }

# 1. 仓库是否存在，不存在就创建
$repoUri = "https://api.github.com/repos/$Owner/$Repository"
$exists = $true
try {
    Invoke-RestMethod -Uri $repoUri -Headers $headers -Method Get -TimeoutSec 20 | Out-Null
    Write-Output "repository exists: $Owner/$Repository"
} catch {
    $exists = $false
}

if (-not $exists) {
    $body = @{
        name        = $Repository
        description = 'Taskbar text outline + icon plate for Windows 11, standalone taskbar text outline and icon plate'
        private     = $false
        has_issues  = $true
        has_wiki    = $false
    } | ConvertTo-Json
    $created = Invoke-RestMethod -Uri 'https://api.github.com/user/repos' -Headers $headers `
        -Method Post -Body $body -ContentType 'application/json' -TimeoutSec 30
    Write-Output ("repository created: " + $created.full_name)
}

# 2. 本地仓库与提交
Push-Location $root
try {
    if (-not (Test-Path (Join-Path $root '.git'))) {
        git init -b main | Out-Null
    }
    git config user.name 'buleng02'
    git config user.email 'buleng02@users.noreply.github.com'

    if (-not (git remote)) {
        git remote add origin $RemoteUrl
    } else {
        git remote set-url origin $RemoteUrl
    }

    git add -A
    $pending = git status --porcelain
    if ($pending) {
        git commit -m 'chore: publish TaskbarOutline' | Out-Null
    }

    # 带 token 的临时 URL 推送，避免把凭据写进 .git/config
    $pushUrl = "https://x-access-token:$Token@github.com/$Owner/$Repository.git"
    # 本机 schannel 的吊销检查常被网络策略挡住，统一走 openssl + 本地根证书包
    $gitArgs = @('-c', 'credential.helper=', '-c', 'http.sslBackend=openssl')
    $bundle = Join-Path $root '.git-ca-bundle.pem'
    if (Test-Path $bundle) { $gitArgs += @('-c', "http.sslCAInfo=$bundle") }
    git @gitArgs push $pushUrl "HEAD:main" 2>&1 | ForEach-Object { Write-Output $_ }

    # 3. Release
    if (-not $SkipRelease) {
        $zip = Join-Path $root 'dist\TaskbarOutline-release.zip'
        if (Test-Path $zip) { Remove-Item $zip -Force }
        $stage = Join-Path $env:TEMP ('tborelease_' + [guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $stage | Out-Null
        Copy-Item (Join-Path $root 'dist\TaskbarOutline.exe') $stage
        Copy-Item (Join-Path $root 'dist\TaskbarOutline.Mod.dll') $stage
        Copy-Item (Join-Path $root 'dist\Uninstall.exe') $stage
        Copy-Item (Join-Path $root 'README.md') $stage
        Copy-Item (Join-Path $root 'tools\refresh-symbols.ps1') $stage
        Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zip
        Remove-Item $stage -Recurse -Force

        $tag = 'v1.2.1'
        $releaseBody = @{
            tag_name = $tag
            name     = 'TaskbarOutline v1.2.1'
            body     = (@(
                '独立版任务栏文字描边 / 图标衬底。解压后运行 TaskbarOutline.exe，卸载用 Uninstall.exe。',
                '',
                '- 修复托盘图标句柄生命周期问题，图标不再偶发空白',
                '- 启动后自动把图标设为「始终显示」，不再被收进隐藏区',
                '- 托盘注册失败时给出明确提示，而不是静默消失',
                '',
                '首次运行若提示缺少符号，执行 refresh-symbols.ps1 重新拉取 Taskbar.View.pdb。'
            ) -join "`n")
            draft    = $false
            prerelease = $false
        } | ConvertTo-Json
        $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$Owner/$Repository/releases" `
            -Headers $headers -Method Post -Body $releaseBody -ContentType 'application/json' -TimeoutSec 30
        Write-Output ("release created: " + $release.html_url)

        # 创建响应里的 upload_url 偶发为空，重新按 tag 取一次更稳
        $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$Owner/$Repository/releases/tags/$tag" `
            -Headers $headers -TimeoutSec 30
        $uploadBase = ($release.upload_url -split '\{')[0]
        if (-not $uploadBase) { throw 'release upload_url missing' }
        $zipBytes = [System.IO.File]::ReadAllBytes($zip)
        Invoke-RestMethod -Uri "$uploadBase?name=TaskbarOutline-release.zip" -Headers $headers `
            -Method Post -Body $zipBytes -ContentType 'application/zip' -TimeoutSec 300 | Out-Null
        Write-Output 'release asset uploaded'
    }
}
finally {
    Pop-Location
}

Write-Output "done: https://github.com/$Owner/$Repository"
