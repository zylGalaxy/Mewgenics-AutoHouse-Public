# 第三方来源与许可记录

构建依赖的固定版本见源码中的 `dependencies.lock.json`。

| 项目 | 来源 | 本次取得的许可 | 当前用途 |
|---|---|---|---|
| Mewjector | https://github.com/githubuser508/mewjector | MIT；Copyright (c) 2026 Mewjector Contributors | 直接依赖，构建验证 |
| MewUI API | https://github.com/Pseudonym-Tim/mewgenics-ui-api | MIT；Copyright (c) 2026 Pseudonym_Tim | 直接依赖，构建验证 |
| JSON for Modern C++ | https://github.com/nlohmann/json | MIT；Copyright (c) 2013-2025 Niels Lohmann | v3.12.0，直接依赖，用于诊断 JSON 及后续配置/快照 |
| LZ4 library | https://github.com/lz4/lz4 | lib/ 为 BSD-2-Clause；Copyright Yann Collet | v1.10.0，仅编译 lib/lz4.c，用于只读解压；不引入 GPL 命令行程序 |

Windows 玩家包包含 Python 3.13.12 官方嵌入发行版，来自 https://www.python.org/ftp/python/3.13.12/python-3.13.12-embed-amd64.zip 。Python Software Foundation 及随附组件许可见包内 runtime/LICENSE.txt。
