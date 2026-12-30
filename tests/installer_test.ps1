#Requires -Version 5.1
<#
.SYNOPSIS
    Проверяет установку, обновление и удаление Firmware Loader для текущего пользователя.
.PARAMETER Installer
    Относительный или полный путь к доверенному EXE, собранному Inno Setup 7.
.EXAMPLE
    .\tests\installer_test.ps1 -Installer .\out\FirmwareLoader-0.10.0-Setup.exe
.NOTES
    Запускайте в Windows без повышения прав, когда приложение ещё не установлено.
    Тест устанавливает standard на русском языке, затем full на английском.
    Рабочий стол и PATH не используются. К платам и драйверам тест не обращается.
    После штатного удаления журналы и тестовые данные остаются в build-msvc.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string] $Installer
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Assert-TestCondition([bool] $Condition, [string] $Message) {
    if (-not $Condition) { throw $Message }
}

function Assert-TestPath([string] $Path, [bool] $Directory) {
    $item = Get-Item -LiteralPath $Path -Force
    Assert-TestCondition ($item.PSIsContainer -eq $Directory) "Неверный тип объекта $Path"
    Assert-TestCondition (-not ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) "Небезопасная ссылка $Path"
}

function Assert-TestRegistration {
    # Команда из реестра служит только для сверки. Никогда не выполняем её.
    Assert-TestPath $build $true
    Assert-TestPath $workspace $true
    Assert-TestPath $app $true
    Assert-TestPath $uninstaller $false
    Assert-TestPath (Join-Path $app 'unins000.dat') $false
    $entry = Get-ItemProperty -LiteralPath $registration
    Assert-TestCondition ($entry.InstallLocation.TrimEnd('\') -eq $app) 'Каталог зарегистрированной установки не совпадает с тестовым.'
    Assert-TestCondition ($entry.UninstallString.Trim().Trim('"') -eq $uninstaller) 'Зарегистрирован другой деинсталлятор.'
}

function Invoke-TestSetup([string] $Program, [string] $Options, [string] $LogName) {
    $log = Join-Path $workspace $LogName
    $commandLine = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG="{0}" {1}' -f $log, $Options
    $process = Start-Process -FilePath $Program -ArgumentList $commandLine -WindowStyle Hidden -PassThru -Wait
    Assert-TestCondition ($process.ExitCode -eq 0) "Код завершения $($process.ExitCode). См. $log"
}

function Invoke-TestCli([string] $Command) {
    # Qt выводит JSON в UTF-8 независимо от текущей кодовой страницы консоли.
    $process = [Diagnostics.Process]::new()
    try {
        $process.StartInfo.FileName = Join-Path $app 'fwloader.exe'
        $process.StartInfo.WorkingDirectory = $app
        $process.StartInfo.Arguments = "$Command --json"
        $process.StartInfo.UseShellExecute = $false
        $process.StartInfo.CreateNoWindow = $true
        $process.StartInfo.RedirectStandardOutput = $true
        $process.StartInfo.StandardOutputEncoding = [Text.Encoding]::UTF8
        [void] $process.Start()
        $output = $process.StandardOutput.ReadToEnd()
        $process.WaitForExit()
        Assert-TestCondition ($process.ExitCode -eq 0) "Ошибка fwloader $Command ($($process.ExitCode)) $output"
        $result = ConvertFrom-Json -InputObject $output
        Assert-TestCondition ($result.ok -eq $true) "Ошибка в JSON от fwloader $Command"
        return $result
    } finally {
        $process.Dispose()
    }
}

function Assert-TestInstallation([bool] $Full) {
    Assert-TestRegistration
    $entry = Get-ItemProperty -LiteralPath $registration
    Assert-TestCondition ($entry.DisplayVersion -eq $version) 'Версия в реестре отличается от VERSION.'
    Assert-TestCondition ([Environment]::GetEnvironmentVariable('Path', 'User') -ceq $originalPath) 'Изменился PATH пользователя.'
    Assert-TestPath (Join-Path $app 'fwloader.exe') $false
    $gui = Join-Path $app 'FirmwareLoader.exe'
    Assert-TestPath $gui $false
    $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($gui)
    Assert-TestCondition ($info.ProductName -eq 'Firmware Loader' -and $info.FileDescription -eq 'Firmware Loader') 'Неверное имя программы GUI.'
    Assert-TestCondition ($info.FileVersion -eq $version -and $info.ProductVersion -eq $version) 'Версия GUI отличается от VERSION.'
    Assert-TestCondition ((Invoke-TestCli '--version').version -eq $version) 'Версия CLI отличается от VERSION.'
    foreach ($binary in 'FirmwareLoader.exe', 'fwloader.exe') {
        $metadata = [Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $app $binary))
        Assert-TestCondition ([string]::IsNullOrWhiteSpace($metadata.LegalCopyright)) "Лишняя строка копирайта в $binary"
        $reference = (Get-FileHash -LiteralPath (Join-Path $build $binary) -Algorithm SHA256).Hash
        $installed = (Get-FileHash -LiteralPath (Join-Path $app $binary) -Algorithm SHA256).Hash
        Assert-TestCondition ($reference -eq $installed) "Установленная программа отличается от сборки $binary"
    }
    Assert-TestPath (Join-Path $app 'licenses\zlib.txt') $false
    Assert-TestPath (Join-Path $app 'licenses\libpng.txt') $false
    Assert-TestPath (Join-Path $app 'licenses\capstone\LICENSE.TXT') $false
    Assert-TestPath (Join-Path $app 'licenses\capstone\LICENSE_LLVM.TXT') $false

    $engines = (Invoke-TestCli 'engines').engines
    foreach ($id in $enginePaths.Keys) {
        $records = @($engines | Where-Object { $_.id -eq $id })
        Assert-TestCondition ($records.Count -eq 1) "Ожидается одна запись о сборке $id"
        $expected = $Full -or $id -ne 'espressif'
        $exe = Join-Path $app $enginePaths[$id]
        Assert-TestCondition ([IO.Path]::GetFullPath($records[0].exe) -eq $exe) "Неверный путь к сборке $id"
        Assert-TestCondition ($records[0].available -eq $expected) "Неверный статус сборки $id"
        Assert-TestCondition ((Test-Path -LiteralPath $exe -PathType Leaf) -eq $expected) "Неверный состав установки для $id"
        if ($expected) {
            $scripts = [IO.Path]::GetFullPath($records[0].scripts)
            Assert-TestCondition ($scripts.StartsWith($app + '\', [StringComparison]::OrdinalIgnoreCase)) "Скрипты $id вне каталога установки."
            Assert-TestPath (Join-Path $scripts 'target\1986ве1т.cfg') $false
        }
    }
    Assert-TestCondition ((Test-Path -LiteralPath $usbTool -PathType Leaf) -eq $Full) 'Неверный состав установки UsbDriverTool.'
    if ($Full) {
        $expectedHash = (Get-FileHash -LiteralPath (Join-Path $root 'UsbDriverTool\UsbDriverTool.exe') -Algorithm SHA256).Hash
        Assert-TestCondition ((Get-FileHash -LiteralPath $usbTool -Algorithm SHA256).Hash -eq $expectedHash) 'Изменился исполняемый файл USB Driver Tool.'
    }
}

function New-TestFixture([string] $RelativePath, [string] $Content) {
    $path = Join-Path $app $RelativePath
    $stream = [IO.File]::Open($path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write)
    try {
        $bytes = [Text.Encoding]::UTF8.GetBytes($Content)
        $stream.Write($bytes, 0, $bytes.Length)
    } finally {
        $stream.Dispose()
    }
    $hashes[$path] = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
}

function Assert-TestFixtures {
    foreach ($path in $hashes.Keys) {
        $hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
        Assert-TestCondition ($hash -eq $hashes[$path]) "Изменён пользовательский файл $path"
    }
}

$uninstallRoot = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall'
$registration = Join-Path $uninstallRoot 'FirmwareLoader.Desktop_is1'
Assert-TestCondition (-not (Test-Path -LiteralPath $registration)) 'У текущего пользователя уже установлен Firmware Loader. Тест отменён.'
if (Test-Path -LiteralPath $uninstallRoot) {
    $previous = @(Get-ChildItem -LiteralPath $uninstallRoot | Where-Object { $_.PSChildName -like '*.FirmwareLoader_is1' })
    Assert-TestCondition ($previous.Count -eq 0) 'Обнаружена прежняя установка Firmware Loader. Тест отменён.'
}
# Даже без записи удаления могла остаться привязка PATH к предыдущей установке.
$markerKey = 'HKCU:\Software\Firmware Loader\Installer'
if (Test-Path -LiteralPath $markerKey) {
    $key = Get-Item -LiteralPath $markerKey
    Assert-TestCondition ($key.GetValueNames() -notcontains 'UserPathEntry') 'Обнаружена прежняя привязка PATH. Тест отменён.'
}
$setup = Get-Item -LiteralPath $Installer
Assert-TestCondition (-not $setup.PSIsContainer -and $setup.Extension -eq '.exe') 'Передайте путь к установочному EXE.'
Assert-TestCondition ([string]::IsNullOrWhiteSpace($setup.VersionInfo.CompanyName)) 'В установщике указан издатель.'
Assert-TestCondition ([string]::IsNullOrWhiteSpace($setup.VersionInfo.LegalCopyright)) 'В установщике есть строка копирайта.'
$root = Split-Path -Parent $PSScriptRoot
$version = (Get-Content -LiteralPath (Join-Path $root 'VERSION') -Raw).Trim()
$originalPath = [Environment]::GetEnvironmentVariable('Path', 'User')
$build = Join-Path $root 'build-msvc'
if (-not (Test-Path -LiteralPath $build)) {
    [void] (New-Item -Path $build -ItemType Directory)
}
Assert-TestPath $build $true
$workspace = Join-Path $build ('Тест-' + [Guid]::NewGuid().ToString('N'))
[void] (New-Item -Path $workspace -ItemType Directory)
Assert-TestPath $workspace $true
$app = Join-Path $workspace 'Моя программа'
$uninstaller = Join-Path $app 'unins000.exe'
$usbTool = Join-Path $app 'UsbDriverTool\UsbDriverTool.exe'
$enginePaths = @{
    xpack = 'openocd-builds\xpack\bin\openocd.exe'
    microsemi = 'openocd\bin\openocd.exe'
    espressif = 'openocd-builds\espressif\bin\openocd.exe'
}
$hashes = @{}
$options = '/SP- /CURRENTUSER /NOICONS /TASKS="" /NOCLOSEAPPLICATIONS /NORESTARTAPPLICATIONS /DIR="{0}"' -f $app
Write-Host "Журналы и тестовые данные в $workspace"
try {
    Write-Host 'Установка standard на русском языке'
    Invoke-TestSetup $setup.FullName "$options /LANG=russian /TYPE=standard" 'standard.log'
    Assert-TestInstallation $false

    Assert-TestPath (Join-Path $app 'config') $true
    New-TestFixture 'config\local.json' @'
{"targets":[{"id":"SMOKE-1","name":"Тестовый МК","base":"0x08000000","size":65536,"pageSize":1024,"targetCfg":"target/stm32f1x.cfg","probes":["jlink"]}]}
'@
    New-TestFixture 'firmware-loader.ini' @'
[General]
ru=true
night=true
'@
    New-TestFixture 'Проект.json' @'
{"devices":[{"id":"cpu","name":"Контроллер","target":"SMOKE-1","probe":"jlink","transport":"swd"}]}
'@

    Write-Host 'Обновление до full на английском языке'
    Assert-TestRegistration
    Invoke-TestSetup $setup.FullName "$options /LANG=english /TYPE=full" 'full.log'
    Assert-TestInstallation $true
    Assert-TestFixtures
    $profiles = (Invoke-TestCli 'targets').targets
    Assert-TestCondition (@($profiles | Where-Object { $_.id -eq 'SMOKE-1' -and $_.name -ceq 'Тестовый МК' }).Count -eq 1) 'CLI не прочитал локальный профиль.'
} finally {
    # Даже при ошибке проверки удаляем только подтверждённую тестовую установку.
    if (Test-Path -LiteralPath $registration) {
        Assert-TestRegistration
        Write-Host 'Штатное удаление тестовой копии'
        Invoke-TestSetup $uninstaller '' 'uninstall.log'
    }
}

Assert-TestCondition (-not (Test-Path -LiteralPath $registration)) 'Осталась регистрация тестовой установки.'
Assert-TestCondition ([Environment]::GetEnvironmentVariable('Path', 'User') -ceq $originalPath) 'После удаления изменился PATH пользователя.'
foreach ($file in @('FirmwareLoader.exe', 'fwloader.exe', 'config\catalog.json') + $enginePaths.Values) {
    Assert-TestCondition (-not (Test-Path -LiteralPath (Join-Path $app $file))) "После удаления остался файл $file"
}
Assert-TestCondition (-not (Test-Path -LiteralPath $usbTool)) 'После удаления остался UsbDriverTool.'
Assert-TestFixtures
Write-Host "Проверка установщика Firmware Loader $version пройдена."
