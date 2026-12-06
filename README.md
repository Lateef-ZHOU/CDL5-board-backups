# CDL5 镜像与驱动源码备份

镜像按板卡版本存放在 GitHub Releases。每个版本的加密包包含一整套匹配的启动件、应用归档（如该版本使用）和文件级 SHA256。镜像含板端登录资料，备份包使用 age 加密。

| 版本 | 来源 | FPGA |
| --- | --- | --- |
| [vendor-5k-0x26091601](https://github.com/Lateef-ZHOU/CDL5-board-backups/releases/tag/vendor-5k-0x26091601) | CDL5 5 kHz 供应商镜像 | Profile 8 · 5 kHz · `0x26091601` |
| [board-2026-12-06-before-ctrl](https://github.com/Lateef-ZHOU/CDL5-board-backups/releases/tag/board-2026-12-06-before-ctrl) | 2026-12-06 板卡部署前镜像 | Profile 7 · 10 kHz · `0x26111901` |
| [board-2026-12-06-cdl5-ctrl](https://github.com/Lateef-ZHOU/CDL5-board-backups/releases/tag/board-2026-12-06-cdl5-ctrl) | 2026-12-06 cdl5_ctrl 板卡镜像 | Profile 7 · 10 kHz · `0x26111901` |

## 驱动源码

- `drivers/cdl5-dma-proxy` 保存供应商交付的 DMA 代理源码、Makefile、PetaLinux recipe 和原有测试工具。部署前后的板端 DMA 模块校验值相同，见两份板卡版本清单。
- `drivers/cdl5-ctrl` 和 `device-tree/system-user.dtsi` 保存配套的控制驱动、UAPI 和设备树源码。板卡版本使用 Xilinx Linux `22b71b41620dac13c69267d2b7898ebfb14c954e`。
- `drivers/SHA256SUMS` 记录源码原件哈希。每个镜像包的文件名、大小和哈希记录在 `versions/`。

## 下载与校验

在对应 Release 下载 `.tar.gz.age` 和同名 `.sha256`。先核对加密包哈希，再用 [age 1.4 或更新版本](https://github.com/FiloSottile/age/releases) 和单独保存的恢复密钥解密。

```powershell
$tag = 'board-2026-12-06-cdl5-ctrl'
$key = Join-Path $env:LOCALAPPDATA 'CDL5BoardBackups/recovery-key.txt'
$expected = (Get-Content "$tag.tar.gz.age.sha256") -split '  ', 2
if ((Get-FileHash "$tag.tar.gz.age" -Algorithm SHA256).Hash -ne $expected[0]) {
    throw '加密备份包 SHA256 校验失败'
}
age -d -i $key -o "$tag.tar.gz" "$tag.tar.gz.age"
if ($LASTEXITCODE -ne 0) { throw '备份包解密失败' }
$out = New-Item -ItemType Directory "$tag-restored"
tar -xzf "$tag.tar.gz" -C $out.FullName
if ($LASTEXITCODE -ne 0) { throw '备份包解压失败' }
Get-Content (Join-Path $out.FullName 'SHA256SUMS') | ForEach-Object {
    $expected, $file = $_ -split '  ', 2
    if ((Get-FileHash (Join-Path $out.FullName $file) -Algorithm SHA256).Hash -ne $expected) {
        throw "SHA256 校验失败 $file"
    }
}
```

将同一个包中校验通过的启动件作为一套恢复。后续备份时为新快照使用唯一标签，并新增对应版本清单和 Release。
