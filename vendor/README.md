# vendor/mpv

仓库不包含 mpv 运行时（体积大，且带独立许可证）。运行/打包前把为 RG SD Plus 编译好的
`mpv` 前缀放到这里：

```text
vendor/mpv/bin/mpv
vendor/mpv/lib/libmpv.so.2 ...
```

要求：mpv 0.41 + FFmpeg 6.1（rkmpp）+ Rockchip MPP + libplacebo，Wayland/GLES 构建，
支持 `--vo=dmabuf-wayland --hwdec=rkmpp`。构建方法见 `mpv_rkmpp_wayland/`（不随本仓库分发）。
