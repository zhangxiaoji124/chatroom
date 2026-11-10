$ErrorActionPreference = "Stop"
$desktop = [Environment]::GetFolderPath("DesktopDirectory")
$shortcutPath = Join-Path $desktop "Chatroom 极客聊天室.lnk"
$workDir = Split-Path -Parent $PSScriptRoot
$targetPath = Join-Path $workDir "build\ChatroomApp.exe"
$iconPath = Join-Path $workDir "web\favicon.ico"

if (-not (Test-Path -LiteralPath $targetPath -PathType Leaf)) {
    throw "未找到桌面启动器 $targetPath，请先构建 ChatroomApp.exe。"
}

$ws = New-Object -ComObject WScript.Shell
$shortcut = $ws.CreateShortcut($shortcutPath)
$shortcut.TargetPath = $targetPath
$shortcut.WorkingDirectory = $workDir
$shortcut.IconLocation = "$iconPath,0"
$shortcut.Description = "Chatroom 极客实时聊天室桌面客户端"
$shortcut.Save()

Write-Host "[成功] 桌面快捷方式已创建: $shortcutPath"
