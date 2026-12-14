# Hostile 头文件语料

<p align="center">
  中文 · <a href="hostile-corpus.md">English</a>
</p>

语料回答一个底层开发者最早会问的问题：**我手边这些头文件，AMC 到底怎么处理？**

它用真实的公开头文件跑 `amc build`，不是 AMC 自己写的夹具。每个结果只有三类：

- **supported** — 声明的符号可以直接构建；
- **rejected** — fail-closed 报告不支持的构造，不写 artifact；
- **ignored** — 只有显式 `[[ignore]]` 签字后才构建成功。

## 当前矩阵

Linux x86-64，Ubuntu 24.04 系统头文件。具体版本随发行版安装；缺失的头文件记为 SKIP。

| 头文件                      | 选择的符号                                                                    | 结果      | 说明                                                  |
| --------------------------- | ----------------------------------------------------------------------------- | --------- | ----------------------------------------------------- |
| `zlib.h`                    | `z_stream`, `zlibVersion`, `inflate`, `deflate`                               | supported | opaque state 指针、函数指针、64 位 size               |
| `sqlite3.h`                 | `sqlite3`, `sqlite3_open`, `sqlite3_close`, `sqlite3_exec`                    | supported | opaque database handle 与回调参数                     |
| `vulkan/vulkan_core.h`      | `VkInstance`, `VkDevice`, `VkPhysicalDeviceFeatures`, `vkCreateInstance`      | supported | handle typedef、大块 plain struct、函数指针           |
| `png.h`                     | `png_struct`, `png_info`, `png_create_read_struct`, `png_destroy_read_struct` | supported | opaque struct、回调指针、版本宏                       |
| `openssl/ssl.h`             | `SSL`, `SSL_CTX`, `SSL_new`, `SSL_free`                                       | supported | 宏密集头文件后面的 opaque handle                      |
| `linux/if.h`                | `ifreq`                                                                       | rejected  | 匿名/具名 union；未签字时 fail-closed                 |
| `linux/if.h` + `[[ignore]]` | `ifreq`, `if_settings`                                                        | ignored   | union record 变成精确 size 的 opaque blob，不暴露字段 |

`linux/if.h` 这一行是关键：它不是被静默接受。第一次构建会以 `unsupported ABI construct` 停止，带上声明名和源码位置，并且不写 artifact。只有显式签字 `ifreq` / `if_settings` 后才继续，而被接受的 union 类型按 opaque 布局 blob 保存，不会伪装成平铺 struct。

## 运行

```bash
ctest --test-dir build -R amc-hostile-corpus-test --output-on-failure
```

测试会在 CTest 工作目录写出 `hostile-corpus.json`：

```json
{
  "cases": [
    { "name": "zlib", "header": "/usr/include/zlib.h", "status": "supported" },
    {
      "name": "linux-uapi-if",
      "status": "ignored",
      "ignores": ["ifreq", "if_settings"]
    }
  ]
}
```

矩阵是支持声明，不是兼容性承诺：今天 supported 的头文件，布局变化后仍会生成不同的 `.abix`。针对某个冻结契约请使用 `amc diff` / `amc verify`。

## 新增语料

在 `packages/tests/python/corpus/hostile_corpus_test.py` 的 `Case` 列表中加入：

- 使用真实安装的头文件和明确的 `symbols`；
- 按观察结果选择 `supported`、`rejected` 或 `ignored`；
- `ignored` 必须列出项目实际接受的顶层声明；
- note 简短、事实性。

不要自动 ignore 所有诊断。矩阵展示的是团队**有意识接受**了什么，不是把所有头文件刷绿。
