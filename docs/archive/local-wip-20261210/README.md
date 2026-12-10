# 本地历史草稿

保留旧 stash 里尚未提交的源码，方便后续查阅。这里是历史资料，不加入当前 SDK 构建，不表示已通过当前 API 的回归。

- `atop-request.patch`：旧通用 ATOP 请求接口草稿；基线 f4531c8622092b656591081a77f6351098722c00^1，对照现有 `iot_atop_call` 后再决定是否使用。
- `role-test.patch`：角色测试增量，排除了同一 stash 中的设备凭据配置。
- `esp_lcd_st7796/`：旧 ESP32 屏幕驱动源码；原 stash 的 managed_components、sdkconfig 和生成资源不入库。

原 stash 均保留，未执行 pop 或 drop。
