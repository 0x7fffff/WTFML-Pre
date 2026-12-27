#Requires -Version 7.0
<#
.SYNOPSIS
    重编游戏内提问的客户端模组（src/companion-mod/），把各目标的 jar 复制到 assets/companion-mod/。

.DESCRIPTION
    用 JAVA_HOME 指的 JDK，要 25。Gradle 由源码里的 wrapper 取；下载缓存跟随 GRADLE_USER_HOME，没设就用 Gradle 的默认位置。
    Gradle 的输出和项目缓存都在 build/companion-mod/ 下。同样的源码重编得到逐字节相同的 jar。
    说明见 docs/dev/COMPANION_MOD.md。

.PARAMETER Test
    编完先跑测试，全部通过才复制。不开游戏窗口。

.EXAMPLE
    pwsh tools/build-companion-mod.ps1 -Test
#>
[CmdletBinding()]
param([switch]$Test)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$source = Join-Path $root 'src/companion-mod'
$build = Join-Path $root 'build/companion-mod'
$assets = Join-Path $root 'assets/companion-mod'

if (-not $env:JAVA_HOME) { throw '先把 JAVA_HOME 指到 JDK 25' }
$java = Join-Path $env:JAVA_HOME 'bin/java'
$release = Get-Content -LiteralPath (Join-Path $env:JAVA_HOME 'release') -Raw
if ($release -notmatch 'JAVA_VERSION="25[."]') { throw "JAVA_HOME 不是 JDK 25：$env:JAVA_HOME" }

$task = $Test ? 'build' : 'assemble'
& $java -cp (Join-Path $source 'gradle/wrapper/gradle-wrapper.jar') org.gradle.wrapper.GradleWrapperMain `
    -p $source --project-cache-dir (Join-Path $build '.gradle') --no-daemon $task
if ($LASTEXITCODE -ne 0) { throw "Gradle 失败，退出码 $LASTEXITCODE" }

New-Item -ItemType Directory -Force -Path $assets | Out-Null
$targets = Get-ChildItem -LiteralPath $source -Directory | Where-Object { Test-Path (Join-Path $_.FullName 'build.gradle') }
foreach ($target in $targets) {
    $jar = Join-Path $build "$($target.Name)/libs/wtfml-companion-$($target.Name).jar"
    Copy-Item -LiteralPath $jar -Destination $assets
    '{0}  {1:N1} KB' -f (Split-Path $jar -Leaf), ((Get-Item -LiteralPath $jar).Length / 1KB)
}
