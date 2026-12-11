# 最近一次测试

全量四组都通过时，改写下面的「全量」，只留最近一次。写明日期、平台、线程模式、通过项数，以及机器的 CPU 型号和实测频率。只跑了部分用例不要写成全量通过。操作步骤仍在 [testing.md](testing.md)。

## 最近一次压测（2026-12-11，bb07983）

12 月 11 日实测结果见[唤醒路径拆分](#latest-blocking-wake)、[真实 MySQL 唤醒延迟](#latest-mysql-wake)、[回声](#latest-echo)、[协程](#latest-coro)和[序列化](#latest-serialization)。

## 数据库版本更新、连接后筛选及聚合筛选（2026-12-11）

SQL 标识符引用修复后的版本另做四路真 MySQL 专项，Windows 和 Linux 的多线程、单线程均通过。每路比较 316 条语句结果、102 次写后全表镜像、两个竞争闸门及 2 张最终表；SQL 导出 CLI 覆盖带引号的标识符和值、两种转义模式，专项内 `registry-static` 通过。测试前后按归属清理通过。Windows 日志为 `.local/efcore-ident-windows-{mt,st}.log`，Linux 日志为 `.local/efcore-final-linux/mt/identifier-validation/` 和 `.local/efcore-final-linux/st/identifier-validation/`。此专项与下方 2026-12-11 提交 `bb07983` 的业务全量分别记录。

最终源码复验：受测 HEAD `98dd5ad` 加工作区改动，测试文件 SHA-256 为 `f980e29605d1d2ef8a994ec39aad96dbf317f8471f4b73f690a8d4cf4f4c3d93`。Windows 和 Linux 的多线程、单线程真 MySQL 专项均通过，专项内 `registry-static` 均通过。四路各比较 315 条语句结果、102 次写后全表镜像和 2 张最终表，SQL 导出 CLI 两种转义模式通过；Windows 日志为 `.local/db-finalsha-windows-{mt,st}.log`。Linux 日志位于 `.local/efcore-final-linux/{mt,st}/`。Linux 多线程首次遇到 libaio 缺失和端口占用，处理后复测通过；单线程额外单独重复 `registry-static` 因缺少私有环境失败，专项内该项通过。此处为专项结果，业务全量另行记录。

## 数据库脚本回放专项（2026-12-11）

Windows 和 Linux 多线程、单线程四路各配对 285 条语句、86 次写后全表及 2 张最终存留表，并覆盖两个锁场景。四路 SQL 导出 CLI 在两种转义模式下均命中非 UTF-8 字符串对应的 31 号行，`registry-static` 均通过，测试前后归属清理成功。Windows 多线程恢复时强制重编，消除了旧对象。最终日志为 Windows `.local/db-restored-force-windows-mt.log`、`.local/db-restored-windows-st.log`，Linux `.local/mysql-linux-latest/mt-mysql.log`、`.local/mysql-linux-latest/st-mysql.log`；Linux 两路 summary 和 cleanup 同在结果目录。本轮为数据库专项，未运行全仓 `all`。

负对照：Windows 单线程仅恢复旧布尔输出时编译报 C2664，证据为 `.local/db-negative-windows-st-build.log` 第 273 行；多线程仅恢复旧 Text 编码时，原生绑定路径通过，脚本回放失败并命中非 UTF-8 行断言，证据为 `.local/db-negative-windows-mt.log` 第 96 行。当前 Python 反例检查覆盖原始参数类型与顺序、缺步骤、相同输入第 2 次结果交换、错行，以及 NULL 与空串等。

## 显式事务、SQL 导出与关联分页专项（2026-12-10）

受测版本为 `3683795` 加本轮工作区改动。Windows MSVC 单线程和多线程、Linux GCC 13 单线程和多线程四路均通过 MySQL 8.4.13 专项及 `registry-static`；四路测试前后按进程归属清理通过。SQL 导出 CLI 在两种转义模式下均通过，四路事务、原子表达式、关联分页及 SQL 导出分组均为 `bad=0`。这是数据库专项，不代表全仓 `all` 通过。

日志分别为：Windows 多线程 `.local/mysql-ef-windows-build/mt-sql-mysql.log`、单线程 `.local/mysql-ef-windows-build/st-sql-mysql.log`；Linux 多线程 `.local/mysql-ef-linux-final/mt/artifacts/mt-mysql.log`、单线程 `.local/mysql-ef-linux-final/st/artifacts/st-mysql.log`。

本轮新增断言覆盖：独立观察连接和事务连接的物理 ID 不同，事务跨等待保持同一连接；池容量计入事务占用，嵌套事务、事务内建表及混合不同上下文的关联被拒绝。事务先读取并按条件扣减，事务内读到新值、观察连接仍读到旧值。重复键 1062 前，独立事务的 `FOR UPDATE NOWAIT` 先得到 3572，确认行已锁定；失败后立即重新加锁读到原值 5，随后禁止对失败事务提交。另核对显式提交和回滚、旧查询失效、持有已完成任务时作用域退出回滚并释放锁、连接归还，以及同一事务操作在途时并发提交返回忙且原操作仍可完成。

原子更新检查两条独立更新均生效、条件不满足时影响零行、重复赋值和无条件更新拒绝且原值不变。关联查询检查连接后排序、分页、左右单侧投影、左连接缺行与空字符串区别、自连接按侧排序、无效排序字段和空页。

Windows 首次真实回归暴露了移动后空客户端的错误阶段、测试夹具共享行的相互影响，以及异步清理后连接归还尚未完成就继续使用池的问题；已分别调整判定及夹具，并等待连接可用。首次结果不能作为最终版本通过的证据。

字段名专项扫描使用隔离的 libclang 18.1.1 环境和 6 个相关翻译单元，扫描 1738 个声明，报告 136 个命中；其中 32 个位于新增或改写行。人工核对后，22 个为成员指针或其参数包、3 个为模板 vector 引用、4 个为 auto 推导的迭代器或已知类型，均为扫描器类型识别误报；另 3 个 span 序列沿用仓库已有 `v` 前缀。未发现其他真实误命名候选；扫描结果限于这 6 个翻译单元。

## 数据库查询与连表专项（2026-12-10）

Windows MSVC 19.41 Release 单线程和多线程的真库 `mysql`、`registry-static`、`mysql-wake` 均通过。结果位于 `.local/query-deadlock-mysql-{mt,st}` 和 `.local/query-deadlock-wake-{mt,st}`。首次构建的 Windows 测试副本遗漏头文件，完整同步后复测通过。

Linux 多线程三项均通过，结果位于 `.local/relations-results/mt`；另在 `lock-repeat-{1,2}` 的两个新库重复验证 1205 锁等待超时、双等待者和 1213 死锁，均通过。Linux 单线程干净重建后，使用新 ELF（Build ID `4e4d6163321ff61b1cdcd04c8489a9f686d96119`）运行三项均通过，结果位于 `.local/relations-results/st-clean`。四路各项新功能分组结果均为 0；1205 锁超时、双等待者及 1213 死锁三个标记在每路各出现一次，Linux 多线程另在两个新库各重复一次。四路测试前后按进程归属清理成功。本记录为数据库专项，不代表全仓矩阵通过。

Linux 单线程首次真库运行出现 SIGSEGV。取证确认远端源码已有空句柄判定，但旧单线程对象、库和测试 ELF 均无 `ReadyStatus`；测试使用的旧 ELF Build ID 为 `ca757534764b2856e130bc1a840bcfdf042497d2`。同步 tar 保留源 mtime，先构建旧版再同步时，新内容可能比已有对象更旧，增量构建沿用旧产物。首次失败及 GDB 证据保留在 `.local/relations-results/st-failed`。

## 数据库条件查询专项（2026-12-10）

Windows 和 Linux 单线程、多线程四路的 `mysql` 与同一数据库夹具启动的 `registry-static` 均通过。每路均输出 `mysql typed query bad=0`、`mysql done bad=0`、`pool done bad=0`，测试前后按进程归属清理成功。Windows 日志位于 `.local/query-mysql-final-{st,mt}`，Linux 日志位于 `.local/query-linux-results/{st,mt}/mysql`。

Windows 附加安全检查首次少传 Redis 路径，补跑通过。Linux 多线程首次端口占用，换端口后通过；单线程重复单独运行 `registry-static` 时缺少夹具变量，报环境阻塞，同一数据库夹具内的该项已通过。本次为专项验证，未运行全仓矩阵。

## 日志输出业务回归（2026-12-08）

最终增量构建后，Windows MSVC x64 Release 多线程和单线程的业务 `all` 各 27 项通过，Unix 专属 `tcp-error-rearm` 跳过；测试前后按归属清理正常。CPU Intel Core i9-11900K，3504 MHz。结果分别在 `.local/log-output-win-20261208/mt-all` 和 `.local/log-output-win-20261208/st-all`。这次是业务 `all`，与下方包含 MySQL 的矩阵记录分开。

Windows 初版检查运行中活动日志文件时遇到共享冲突，夹具已改为关闭进程后核对文件内容。

远程 Linux GCC 13 Release 多线程和单线程均干净构建，定向 `log-output` 及业务 `all` 28/28 通过，测试前后按归属清理成功。多线程 CPU Intel Xeon Platinum 8255C，2494.140 MHz；单线程 CPU Intel Xeon Gold 6271C，2593.904 MHz。结果分别在 `~/openidea-test-results/logclean-{mt,st}-{target,all}`。两路均通过 FIFO 2 MiB 阻塞、拒绝及排空检查，并验证 `/dev/full` 写入故障以非零状态退出。

Linux 单线程首轮因文件旧 mtime 复用了不含 TRACE 解析的旧对象；干净构建后同一断言通过。本次只记录业务 `all`，未运行该版本额外 MySQL 或 ASan。

最终括号内流式日志版本的 `log-output` 专项在 Windows 和远程 Linux 单、多线程四路均通过，归属清理成功；覆盖前置、覆盖、摘除恢复及百分号原样输出和 printf。Windows 结果为 `.local/log-output-win-20261208/{mt,st}-atomic`，Linux 为 `~/openidea-test-results/log-restore-{mt,st}`。上述业务 `all` 对应较早版本，最终版本本次只运行该专项。

## 应用启动与错误诊断验收（2026-11-27）

本轮受测 HEAD `b5a27ecca98f9053d72fb851bfdde38f482def60` 加工作区改动；四路全量的 poll 基线不完全相同，不能记为拟提交树四路全量。Windows MT/ST 和远程 Linux MT 全量含本地未提交的 `oi_poll.cpp` 差异（SHA-256 `50c2e641123e266e60a3f23a9694ff9d3d30227473127c7715f57c45f2ae0016`）；远程 Linux ST 全量及其余三路定向补验使用 HEAD 版 poll（SHA-256 `5586b5860e9f783ff230c96b9111cc354c3181baaecff0920b3c5c868f91c3b9`）。

- Windows MSVC x64 Release MT/ST 全量矩阵均通过，分别 25 项通过、Unix 专属 `tcp-error-rearm` 跳过；耗时 681.7/685.2 秒，CPU Intel Core i9-11900K，测后 CIM 3504 MHz。结果在 `.local/appopt-final-20261127/windows-mt`、`.local/appopt-final-20261127/windows-st`。两路均实际输出第二监听失败后释放及重启、Web 上游异常的通过标记。
- 远程 Linux GCC 13 Release MT 的工作树全量 26/26 及 ASan/UBSan 通过，CPU Xeon Platinum 8255C，测后采样 2494.140 MHz；结果为 `~/openidea-test-results/appopt-final-mt-20261127`。HEAD 版 poll 另跑 hold、web、tcp-error-rearm 均通过，结果分别为 `~/openidea-test-results/appopt-commit-mt-hold`、`appopt-commit-mt-web`、`appopt-commit-mt-tcp`。
- 远程 Linux GCC 13 Release ST 的拟提交树全量 26/26 及 ASan/UBSan 通过，CPU Xeon Gold 6271C，测后采样 2593.904 MHz；结果为 `~/openidea-test-results/appopt-commit-st-20261127`。其中 hold、web、tcp-error-rearm 均通过。
- Windows MT/ST 的拟提交树 hold、web 业务均通过，结果在 `.local/appopt-commit-windows-{mt,st}-{hold,web}`。ST hold 矩阵的配置探针一次返回 41 但输出为空，web 矩阵重测通过；独立重复两种参数顺序各 100 次时，`--test-hooks --config` 出现 2 次相同空输出，原因未确认，证据在 `.local/appopt-commit-windows-st-config-repeat.json`。
- 首轮四路因第二监听失败进程的预期非零退出被清理器误判而失败；修复后第二轮业务均通过，但旧安全单测未 mock 新增探针而失败。更新 mock 后上述最终矩阵和定向检查通过，原结果保留。四路前后按归属清理通过。
- 四路业务 Redis 用例均通过；安全脚本单元测试中未传 Redis 可执行文件的单项跳过不是业务 Redis 跳过。本轮 Windows、Linux MT/ST 均未运行 MySQL 或静态路由专项。Linux 两路全量运行 ASan/UBSan；Windows 不运行该 Linux 探针。

## 日志文件与测试工具复验（2026-11-26，本轮矩阵未四路通过）

本轮四路业务 `all` 均通过，日志跨日、断连合同、慢盘和写满定向用例也在 Windows、远程 Linux 的单/多线程通过；不能据此把四路矩阵记为全量通过。此前「全量」记录保留。

- Windows MT 矩阵通过，耗时 672.1 秒；ST 业务全量通过，但矩阵因 `parallel-lane-tests` 的真实 robocopy 同时间戳覆盖失败而失败，耗时 694.5 秒。结果在 `.local/todo8-stable-windows-mt` 和 `.local/todo8-stable-windows-st`；Windows CPU 为 Intel Core i9-11900K，测试中 CIM 3504 MHz。修复后工具单项两模式另行通过，不抹去原矩阵失败。
- 远程 Linux MT/ST 的 26 项业务、MySQL、静态路由和 ASan/UBSan 通过，但两路 `test-safety` 在 Python 3.12 因静态嵌套层数过多而失败，矩阵 `passed=false`、`completed=false`。MT/ST 修复后 safety 单独均通过（各 48 项，3 跳过），清理通过；ST 日志为 `st-safety-retest-20261126.log`。两机 localhost 双栈回退子检查因地址族环境受限未覆盖。MT CPU Xeon Platinum 8255C 2494.140 MHz，ST CPU Xeon Gold 6271C 2593.904 MHz；结果分别为 `mt-closure-full-20261126-194746`、`st-closure-full-20261126-194801`。
- 两平台各路归属清理通过。Windows 真 MySQL 和静态路由两模式通过，记录在 `.local/mysql-final-windows-mt`、`.local/mysql-final-windows-st`。Windows ST 的阻塞唤醒专项为 100000 样本，trace 和 native 完整，结果含 `wake-metrics.json`；本轮不以不同机器的耗时设阈值。
- 唤醒性能单线程专项：远程 Linux 的 100000 次串行空任务三轮平均分别为 13.590、13.840、13.800 微秒；真 MySQL 的 `mysql_direct_finish_to_resume` 为 1000 样本，p50/p95/p99 分别 15.241/25.457/32.247 微秒，逐段结果在 `st-wake-20261126-200353`。Windows ST 同一轮的串行空任务平均 39.265 微秒；独立 trace 的 `trace_total` p50/p95/p99 为 36.1/69.2/96.5 微秒。串行整链与独立打点采样分别记录，不将两者相减或混为同一测量。
- Windows `web-stop` 单/多线程各做两轮 control、idle、stop：control 每轮完整接收 9437184 字节；idle 零退出后收到 RST；活跃响应停服每轮收到 8185 字节后 RST，诊断失败。结果位于 `.local/webstop-final-windows-mt`、`.local/webstop-final-windows-st`。这是旧版已观察行为；现已确定有界排空合同，新行为的验收以当次结果为准。

## 全量（2026-12-11，提交 bb07983）

受测提交 `bb07983eca2bf37ca1f9da2e78838fe84e5eca3b`。四路均干净重编，启用测试钩子，矩阵汇总均通过；测试前后按归属清理成功。Windows 两份隔离副本排除了 `.codex`，状态仅显示其钩子配置删除，源码与提交一致。

| 平台 | 线程 | 业务 `all` | CPU 与频率 | 结果目录 |
| --- | --- | --- | --- | --- |
| Windows MSVC x64 Release | 多线程 | 27 项通过，1 项跳过 | AMD Ryzen 7 9800X3D，性能计数器频率 4700 MHz | `.local/full-bb07983/windows-mt/` |
| Windows MSVC x64 Release | 单线程 | 27 项通过，1 项跳过 | 同上 | `.local/full-bb07983/windows-st/` |
| 远程 Linux GCC 13 Release | 多线程 | 28/28 通过 | Intel Xeon Platinum 8255C，采样 2494.140 MHz | `.local/full-bb07983/linux-mt/full-bb07983-mt-20261211/` |
| 远程 Linux GCC 13 Release | 单线程 | 28/28 通过 | Intel Xeon Gold 6271C，采样 2593.904 MHz | `.local/full-bb07983/linux-st/` |

Windows 跳过的是 Unix 专属 `tcp-error-rearm`；Linux 两路矩阵均包含 ASan。两台 Linux 的 localhost 仅解析出 IPv4，双地址族回退子项因环境阻塞，显式 IPv6 主机检查通过。四路均实际输出 `hold done bad=0`。真 MySQL 和静态注册专项另见上方记录，与本次业务全量分开执行。

## 收包额度与解码预算复验（2026-11-25 晚，历史记录）

2026-12-11 对提交 `bb07983` 的当前复验：Windows 和远程 Linux 单、多线程的正式 Hold 及 RPC 限额、Redis 超长拒绝专项均重新通过；WSL 单、多线程全量也包含并通过这些检查。六路均输出配置接收限额和二进制容器标记，140 万个字符串计入解码预算的开销为 84000000 字节（`charged`），对应帧长 44800326 字节，结果 `code=0 bad=0`。RPC 默认限额 67108872/67108873 字节、配置限额 1048576/1048577 字节，以及 Redis 超过 1048576 字节拒绝均通过。证据在 `.local/perf-bb07983/windows/`、`.local/perf-bb07983/linux-{mt,st}/` 和 `.local/perf-bb07983/wsl-all/`。下述 2026-11-25 的注错与清理失败属于历史实验，本次没有重复注错，也没有复现该次清理失败。

受测 HEAD `1ce19f1a4c33b1751b80dd2b583801f388dcd835` 加工作区改动：默认接收额度恢复 64 MiB + 8、解码预算取 max(64 MiB, 4 × 帧上限)、redisserver 超限拒绝日志、`test_config_macros.py` 在 Linux 固定 g++-13，以及对应用例与文档。四路都由 `tools/parallel_matrix.py` 跑 `--case all`，同时开跑同一份源码。Linux 用本机 WSL（Ubuntu 20.04，GCC 13.1），不是远程机器；WSL 自带 OpenSSL 1.1.1，按 [testing.md](testing.md) 第 2 节用 `/root/opt/openssl-3.0.18` 静态链接。

| 平台 | 线程 | CPU | 频率读数 MHz | `all` 结果 | 矩阵状态 | 耗时 |
| --- | --- | --- | --- | ---: | --- | --- |
| Windows | 多线程 | Intel Core i9-11900K | 未另采 | **21/22，失败** | registry 业务 PASS 后临时目录清理 WinError 5；exit=1、passed=false、completed=false | 582.7 秒 |
| Windows | 单线程 | Intel Core i9-11900K | 未另采 | 22/22 | exit=0、passed=true、completed=true | 609.8 秒 |
| WSL Linux | 多线程 | Intel Core i9-11900K | 3503.997（`/proc/cpuinfo` 采样） | 22/22 | exit=0、passed=true、completed=true | — |
| WSL Linux | 单线程 | Intel Core i9-11900K | 3503.997（同上） | 22/22 | exit=0、passed=true、completed=true | — |

2026-11-25 四路都出现当时新断言的成功标记：`hold decode budget scaled words=1400000 charged=84000000 frame=44800326 code=0 bad=0`、`hold receive limit configured receive=1048576 frame=1048568 load=0`、`rpc default receive exact=67108872 over=67108873 PASS`、`rpc configured receive exact=1048576 over=1048577 PASS`、`redis oversized command rejected limit=1048576 PASS`、`hold batch bind failure caught=1 registered=1 submits=1 drops=1 elapsed=... bad=0`，以及汇总小预算边界、16 MiB 放大和 6000 字节容量检查的 `hold binary container bad=0`。

失败路径：把 `SetDecodeBudget` 那一行临时去掉、其余不变，Windows 多线程 hold 输出 `hold decode budget scaled ... code=-1 bad=1`，服务端 `decode_request ... reason=ParserException`，用例失败；恢复后通过。

**Windows MT 清理失败边界**：`registry PASS seconds= 0.23` 之后 `TemporaryDirectory.cleanup` 删除 `oi-regression-p0-f5oql9zw\bin\ipcclient.exe` 报 `[WinError 5]`，其后 `udp`、`multi`、`local`、`web`、`web-coro` 业务均 PASS。目录留存 25 文件、30,978,331 字节；事后 CIM 无该目录下的进程，独占打开 `ipcclient.exe` 成功，只说明事后无持续占用，报错瞬间的占用者未取到。结果目录：`.tmpfiles/win-par/`、`.tmpfiles/wsl-par2/`（工作区临时目录，不入库）。

2026-11-25 该轮未跑 ASan、coro、mysql、registry-static。

## 最终排版后复验（2026-11-25，历史记录）

2026-12-11 当前提交的 Windows clang-format 检查通过，检查 261 个文件，结果在 `.local/perf-bb07983/windows/clang-format.log`；它不改变下方历史失败的结论。WSL 的同提交单、多线程业务全量各 28/28 及 ASan 通过，矩阵 `passed=true`、`completed=true`；CPU 为 Ryzen 7 9800X3D，后续协程和回声专项时 `/proc/cpuinfo` 采样均为 4699.914 MHz，非全量运行时读数。结果在 `.local/perf-bb07983/wsl-all/`、采样在 `.local/perf-bb07983/wsl-{mt,st}-*-cpu.log`。这与下述 2026-11-25 Windows 清理失败是不同轮次。

当时 Windows ST、远程 Linux MT/ST 三路 22/22，Windows MT 21/22。

**Windows MT 清理失败**：registry 业务 PASS 后，`TemporaryDirectory.cleanup` 删除临时客户端 exe 报 `[WinError 5] Access is denied`；官方前后归属清理均 exit=0、残留进程数 0，但不能抵消目录清理失败。保留目录 `C:/Users/Admin/AppData/Local/Temp/oi-regression-p0-cs6eqfri`，**25 文件、30,969,999 字节（约 30.97 MB）**。事后 5 个归属 PID 均不存在、CIM 无同目录进程，非只读且 ACL FullControl，独占读/DELETE 开句柄成功、Restart Manager 无占用者；只证明事后无持续占用，**报错瞬间原因未知**，不猜杀毒、不视为已修。身份与留存证据见 [main-vs-tested](<C:/Users/Admin/openidea-test-results/resume-20261125-final/par-windows-mt/main-vs-tested.json>)、[lane-after-identity](<C:/Users/Admin/openidea-test-results/resume-20261125-final/par-windows-mt/lane-after-identity.json>)、[source-after](<C:/Users/Admin/openidea-test-results/resume-20261125-final/par-windows-mt/source-after.json>)、[retained-registry-directory](<C:/Users/Admin/openidea-test-results/resume-20261125-final/par-windows-mt/retained-registry-directory.json>)。不改脚本、不再重跑刷绿。

**其他门禁边界**：全仓 clang-format 18.1.8 检查仍有 **13 份 HEAD 既有格式失败**，不能声称全仓格式通过。

## 显式用例

2026-12-11 同提交补验与前面的业务全量分开记录：

- 数据库：Windows 和远程 Linux 单、多线程的真实 MySQL 功能及夹具内 `registry-static` 均通过；每路比较 316 条语句、102 次写后镜像、两个竞争闸门和两张最终表。日志位于 `.local/perf-bb07983/windows/`、`.local/perf-bb07983/linux-st/` 和 `.local/perf-bb07983/linux-mt/`。
- 时间轮与配置：Windows 和远程 Linux 单、多线程重新运行 Hold，时间轮积压依次为 1/2/3，边界 18 次且 `bad=0`。Windows 和远程 Linux 单、多线程的配置宏通过；Windows 和远程 Linux 单、多线程两个定时器整数键的非法值及缺省启动通过。远程 Linux 多线程的参数和旧线程键检查也通过。WSL 单、多线程的两个非法整数键与缺省启动均通过。证据在上述平台目录及 `.local/perf-bb07983/wsl-{mt,st}-timer-config.log`。
- HTTP 与注册发现：Windows 和远程 Linux 单、多线程重新运行 Web 和注册发现并通过。远程 Linux 默认 localhost 仅有 IPv4，双地址族回退受环境限制，显式 IPv6 检查通过；两台机器隔离 mount namespace 均因 uid_map 不允许写入而失败，未修改全局 hosts。WSL 在隔离 mount namespace 内受控解析为 IPv6、IPv4，IPv4-only 服务收到首请求，单线程 2.9 ms、多线程 3.2 ms，两路正式 Web 均通过；宿主 hosts 前后哈希一致。未采集系统调用跟踪，该结果只证明解析顺序与最终业务成功。证据在 `.local/perf-bb07983/linux-{mt,st}/` 和 `.local/perf-bb07983/wsl-dual/`。

### 回归验收专项（2026-11-25 早先历史记录，当时未重跑）

Windows 多线程和单线程的 `coro` 定向用例均完成 10 万次挂起唤醒、100 万个空任务并报告 `bad=0`；Windows 单线程实际计数为 held=100000、wake=100000、done=1000000。Windows HTTP 保留响应缓冲的故障负例输出 `retained=63 bad=1`。Linux 单线程启用测试钩子后，唤醒分段七项各有 100000 个样本；删除标记后实际运行失败，随后恢复 OFF 构建。上述专项独立于全量 22 项。


### 时间轮、HTTP 与配置定向验证（2026-11-24）

2026-11-24 该轮不是同一最终源码的四路全量。旧时间轮级联语义的对照出现目标 tick 20、实际 tick 21；新版边界回归检查 18 次准点执行且不重入，Linux 多线程输出 `hold timer boundaries phase=3 calls=18 bad=0`。Windows 的 localhost 双栈回退专项耗时 868.8 ms；两台远程 Linux 的 localhost 只解析到 IPv4，不能在这两台验证双栈回退。

较早的 Linux 多线程、单线程各跑了 22 项业务全量以及 MySQL 和静态注册发现；MySQL 的行映射、行操作和客户端检查均为 `bad=0`。多线程那轮安全检查因测试脚本语法失败，修正后使用相同 Redis 配置单独重跑 45 项通过，原矩阵汇总仍为失败；单线程矩阵汇总通过。这两轮早于最后的配置读取调整，不能当作最终源码全量。

随后对最终直接读取实现做定向验收：Linux 两种线程模式的配置宏兼容和整数越界测试、两个定时器整数配置非法值的启动拒绝及缺省启动均通过；多线程另验证旧线程键拒绝和时间轮专项，均通过。

Linux 单线程旧续期行为对照使用同一正式积压探针、50ms tick，以测试访问回拨单调时间基点 220ms：三次 Update 后的累计回调数为 `3/3/3`，首次补跑三次，探针输出 `bad=1`、退出 255。新版 Linux 多线程与单线程分别输出 `first=1 second=2 final=3 child_first=0 child=1 stop=1 ticks=1/6 bad=0`：每次 Update 后累计次数依次为 1、2、3，首次回调新登记的 1ms 定时器不在首次 Update 补跑，Stop 只执行一次。探针在首次回调中实际等待 60ms；此定向故障注入不代表生产 poll 线程允许阻塞。

2026-11-21，同一工作区跑了不进 `--case all` 的协程、数据库和序列化。都是退出码 0。这不是全量。2026-11-21 该轮回声没有重跑。Linux 用记录中的远程机器。本机 Windows 频率沿用上面全量记录的 CIM 值，2026-11-21 该轮没有另采。

数据库功能用例四路都是 `mysql row mapping bad=0`、`mysql rows bad=0`、`mysql done bad=0`。

<a id="latest-blocking-wake"></a>
### 唤醒路径拆分（2026-12-11，单线程）

提交 `bb07983`，Windows Ryzen 7 9800X3D（采样 4700 MHz）、远程 Linux Xeon Gold 6271C（采样 2593.904 MHz），Release、测试钩子开启。每轮独立预热 100 次、采样 100000 次；未打点整链和分段是独立运行，不能相减。原生对照采用协调线程和工作线程交接，边界不同，不能把差值归因框架。结果分别在 `.local/perf-bb07983/windows/` 与 `.local/perf-bb07983/linux-st/`。

未打点空回调整链总耗时，单位毫秒：Windows 三轮 3721.644、4176.781、3671.668；Linux 三轮 1386.678、1346.762、1354.433。

下表每项均为 100000 个配对样本；总和单位毫秒，均值、分位和最大值单位微秒，均值为 `sum_us / n`，≥1ms 是该项慢样本数。各轮分位数不可合并或相加。

| 平台 | 轮次 | 指标 | 总和 ms | 均值 µs | p50 | p95 | p99 | max | ≥1ms |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | 1 | 提交→工人开始 | 754.176 | 7.542 | 6.400 | 12.600 | 17.600 | 172.600 | 0 |
| Windows | 1 | 工人执行 | 6.454 | 0.065 | 0.100 | 0.200 | 0.200 | 11.400 | 0 |
| Windows | 1 | 工人完成→发布 | 5.698 | 0.057 | 0.100 | 0.100 | 0.200 | 25.900 | 0 |
| Windows | 1 | 发布→poll | 1856.352 | 18.564 | 14.900 | 32.300 | 41.500 | 177.600 | 0 |
| Windows | 1 | poll→恢复 | 863.811 | 8.638 | 5.800 | 20.500 | 29.700 | 413.300 | 0 |
| Windows | 1 | 工人完成→恢复 | 2725.861 | 27.259 | 20.500 | 50.700 | 67.800 | 451.600 | 0 |
| Windows | 1 | 分段整次 | 3486.491 | 34.865 | 28.100 | 61.900 | 81.300 | 466.500 | 0 |
| Windows | 1 | 协调→工人 | 29.412 | 0.294 | 0.300 | 0.500 | 0.600 | 66.800 | 0 |
| Windows | 1 | 工人→协调 | 47.997 | 0.480 | 0.500 | 0.600 | 1.000 | 44.300 | 0 |
| Windows | 1 | 原生往返 | 77.409 | 0.774 | 0.700 | 0.900 | 1.200 | 85.800 | 0 |
| Windows | 2 | 提交→工人开始 | 908.066 | 9.081 | 8.400 | 14.000 | 19.600 | 961.700 | 0 |
| Windows | 2 | 工人执行 | 11.251 | 0.113 | 0.100 | 0.200 | 0.300 | 44.700 | 0 |
| Windows | 2 | 工人完成→发布 | 8.457 | 0.085 | 0.100 | 0.200 | 0.200 | 35.600 | 0 |
| Windows | 2 | 发布→poll | 2368.172 | 23.682 | 20.400 | 36.700 | 43.900 | 241.100 | 0 |
| Windows | 2 | poll→恢复 | 1301.575 | 13.016 | 11.300 | 27.100 | 38.100 | 464.400 | 0 |
| Windows | 2 | 工人完成→恢复 | 3678.203 | 36.782 | 31.900 | 60.900 | 78.800 | 481.100 | 0 |
| Windows | 2 | 分段整次 | 4597.520 | 45.975 | 40.600 | 73.400 | 95.400 | 1019.400 | 1 |
| Windows | 2 | 协调→工人 | 33.837 | 0.338 | 0.300 | 0.500 | 0.600 | 60.600 | 0 |
| Windows | 2 | 工人→协调 | 42.470 | 0.425 | 0.400 | 0.600 | 0.600 | 40.300 | 0 |
| Windows | 2 | 原生往返 | 76.307 | 0.763 | 0.700 | 0.800 | 1.100 | 71.400 | 0 |
| Windows | 3 | 提交→工人开始 | 803.954 | 8.040 | 7.100 | 12.900 | 17.700 | 474.600 | 0 |
| Windows | 3 | 工人执行 | 9.854 | 0.099 | 0.100 | 0.200 | 0.200 | 11.800 | 0 |
| Windows | 3 | 工人完成→发布 | 6.373 | 0.064 | 0.100 | 0.100 | 0.200 | 9.500 | 0 |
| Windows | 3 | 发布→poll | 2020.910 | 20.209 | 16.600 | 33.700 | 40.900 | 253.900 | 0 |
| Windows | 3 | poll→恢复 | 986.655 | 9.867 | 6.500 | 22.200 | 30.900 | 292.700 | 0 |
| Windows | 3 | 工人完成→恢复 | 3013.939 | 30.139 | 24.300 | 53.500 | 68.200 | 311.300 | 0 |
| Windows | 3 | 分段整次 | 3827.746 | 38.277 | 32.600 | 65.100 | 82.100 | 549.600 | 0 |
| Windows | 3 | 协调→工人 | 32.200 | 0.322 | 0.300 | 0.400 | 0.600 | 31.200 | 0 |
| Windows | 3 | 工人→协调 | 42.519 | 0.425 | 0.400 | 0.500 | 0.600 | 34.700 | 0 |
| Windows | 3 | 原生往返 | 74.719 | 0.747 | 0.700 | 0.800 | 1.000 | 38.700 | 0 |
| Linux | 1 | 提交→工人开始 | 626.726 | 6.267 | 5.481 | 9.573 | 13.593 | 1838.725 | 4 |
| Linux | 1 | 工人执行 | 5.700 | 0.057 | 0.044 | 0.174 | 0.222 | 8.655 | 0 |
| Linux | 1 | 工人完成→发布 | 6.133 | 0.061 | 0.062 | 0.069 | 0.076 | 8.380 | 0 |
| Linux | 1 | 发布→poll | 575.398 | 5.754 | 5.232 | 5.622 | 12.061 | 1961.667 | 6 |
| Linux | 1 | poll→恢复 | 287.754 | 2.878 | 2.643 | 3.179 | 8.919 | 181.648 | 0 |
| Linux | 1 | 工人完成→恢复 | 869.284 | 8.693 | 7.955 | 9.135 | 16.272 | 1971.668 | 6 |
| Linux | 1 | 分段整次 | 1501.710 | 15.017 | 13.535 | 20.327 | 27.132 | 2000.416 | 13 |
| Linux | 1 | 协调→工人 | 422.358 | 4.224 | 4.095 | 4.211 | 9.580 | 264.909 | 0 |
| Linux | 1 | 工人→协调 | 425.116 | 4.251 | 4.111 | 4.238 | 9.220 | 609.865 | 0 |
| Linux | 1 | 原生往返 | 847.474 | 8.475 | 8.208 | 8.507 | 15.460 | 660.148 | 0 |
| Linux | 2 | 提交→工人开始 | 554.218 | 5.542 | 5.327 | 5.683 | 11.766 | 589.073 | 0 |
| Linux | 2 | 工人执行 | 6.364 | 0.064 | 0.048 | 0.199 | 0.232 | 54.459 | 0 |
| Linux | 2 | 工人完成→发布 | 5.036 | 0.050 | 0.046 | 0.062 | 0.076 | 7.945 | 0 |
| Linux | 2 | 发布→poll | 529.280 | 5.293 | 5.117 | 5.416 | 11.312 | 835.216 | 0 |
| Linux | 2 | poll→恢复 | 275.788 | 2.758 | 2.793 | 2.994 | 3.408 | 52.491 | 0 |
| Linux | 2 | 工人完成→恢复 | 810.104 | 8.101 | 7.931 | 8.332 | 15.310 | 842.690 | 0 |
| Linux | 2 | 分段整次 | 1370.686 | 13.707 | 13.310 | 14.079 | 22.134 | 850.446 | 0 |
| Linux | 2 | 协调→工人 | 441.848 | 4.418 | 4.150 | 7.635 | 9.752 | 466.776 | 0 |
| Linux | 2 | 工人→协调 | 446.714 | 4.467 | 4.152 | 7.690 | 10.045 | 963.160 | 0 |
| Linux | 2 | 原生往返 | 888.562 | 8.886 | 8.304 | 15.203 | 17.556 | 983.182 | 0 |
| Linux | 3 | 提交→工人开始 | 562.196 | 5.622 | 5.344 | 5.688 | 11.899 | 1022.067 | 1 |
| Linux | 3 | 工人执行 | 6.578 | 0.066 | 0.049 | 0.202 | 0.237 | 8.533 | 0 |
| Linux | 3 | 工人完成→发布 | 4.892 | 0.049 | 0.045 | 0.060 | 0.072 | 8.589 | 0 |
| Linux | 3 | 发布→poll | 528.775 | 5.288 | 5.086 | 5.381 | 11.245 | 1243.633 | 2 |
| Linux | 3 | poll→恢复 | 281.904 | 2.819 | 2.832 | 3.013 | 3.512 | 140.966 | 0 |
| Linux | 3 | 工人完成→恢复 | 815.571 | 8.156 | 7.945 | 8.362 | 15.351 | 1254.819 | 2 |
| Linux | 3 | 分段整次 | 1384.345 | 13.843 | 13.344 | 14.141 | 22.210 | 1262.743 | 3 |
| Linux | 3 | 协调→工人 | 454.555 | 4.546 | 4.134 | 8.228 | 10.048 | 317.562 | 0 |
| Linux | 3 | 工人→协调 | 461.516 | 4.615 | 4.144 | 8.271 | 10.008 | 1794.942 | 2 |
| Linux | 3 | 原生往返 | 916.071 | 9.161 | 8.282 | 16.197 | 17.535 | 1798.902 | 2 |

<a id="latest-mysql-wake"></a>
### 真实 MySQL 唤醒延迟（2026-12-11，单线程）

两平台各三轮真实 MySQL（Windows 8.0.42、远程 Linux 8.4.13），预热 100 次、采样 1000 次，测试前后归属清理成功。直接 SQL 完成到恢复为直接路径；Execute、Reset 后界到恢复还包括清理，整次调用也是上界。下表总和为毫秒，均值和分位均为微秒；每轮独立统计。

| 平台 | 轮次 | 指标 | 总和 ms | 均值 µs | p50 | p95 | p99 | max | ≥1ms |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | 1 | 空回调完成→恢复 | 32.183 | 32.183 | 28.600 | 53.600 | 76.100 | 167.100 | 0 |
| Windows | 1 | 直接提交→工人开始 | 10.832 | 10.832 | 10.300 | 14.300 | 19.300 | 23.400 | 0 |
| Windows | 1 | 直接 SQL 执行 | 481.500 | 481.500 | 476.000 | 595.000 | 654.800 | 748.000 | 0 |
| Windows | 1 | 直接完成→恢复 | 42.223 | 42.223 | 44.400 | 56.600 | 78.200 | 145.400 | 0 |
| Windows | 1 | Execute 后界→恢复 | 314.981 | 314.981 | 317.100 | 394.600 | 481.200 | 546.100 | 0 |
| Windows | 1 | Reset 后界→恢复 | 43.934 | 43.934 | 46.200 | 58.900 | 69.300 | 226.800 | 0 |
| Windows | 1 | 整次调用 | 553.119 | 553.119 | 557.200 | 673.300 | 757.000 | 881.000 | 0 |
| Windows | 2 | 空回调完成→恢复 | 28.064 | 28.064 | 21.700 | 49.800 | 65.600 | 90.100 | 0 |
| Windows | 2 | 直接提交→工人开始 | 8.751 | 8.751 | 8.400 | 13.200 | 20.100 | 47.100 | 0 |
| Windows | 2 | 直接 SQL 执行 | 350.155 | 350.155 | 328.600 | 540.300 | 689.400 | 878.700 | 0 |
| Windows | 2 | 直接完成→恢复 | 30.492 | 30.492 | 26.500 | 50.600 | 83.900 | 119.300 | 0 |
| Windows | 2 | Execute 后界→恢复 | 233.459 | 233.459 | 216.000 | 360.900 | 425.200 | 562.100 | 0 |
| Windows | 2 | Reset 后界→恢复 | 31.810 | 31.810 | 27.700 | 52.100 | 77.400 | 96.000 | 0 |
| Windows | 2 | 整次调用 | 402.234 | 402.234 | 387.400 | 600.100 | 715.700 | 876.600 | 0 |
| Windows | 3 | 空回调完成→恢复 | 37.559 | 37.559 | 34.000 | 61.400 | 72.000 | 283.500 | 0 |
| Windows | 3 | 直接提交→工人开始 | 10.695 | 10.695 | 10.100 | 14.700 | 19.800 | 31.900 | 0 |
| Windows | 3 | 直接 SQL 执行 | 494.784 | 494.784 | 490.700 | 608.400 | 675.200 | 800.200 | 0 |
| Windows | 3 | 直接完成→恢复 | 42.771 | 42.771 | 44.700 | 59.100 | 69.400 | 210.400 | 0 |
| Windows | 3 | Execute 后界→恢复 | 288.998 | 288.998 | 287.000 | 398.500 | 461.000 | 644.100 | 0 |
| Windows | 3 | Reset 后界→恢复 | 40.072 | 40.072 | 42.500 | 57.100 | 80.600 | 189.000 | 0 |
| Windows | 3 | 整次调用 | 505.921 | 505.921 | 503.600 | 671.500 | 763.300 | 956.100 | 0 |
| Linux | 1 | 空回调完成→恢复 | 8.022 | 8.022 | 7.870 | 8.270 | 15.437 | 34.868 | 0 |
| Linux | 1 | 直接提交→工人开始 | 8.424 | 8.424 | 7.992 | 8.820 | 19.646 | 35.954 | 0 |
| Linux | 1 | 直接 SQL 执行 | 265.891 | 265.891 | 264.288 | 287.374 | 333.944 | 553.747 | 0 |
| Linux | 1 | 直接完成→恢复 | 15.488 | 15.488 | 14.838 | 17.403 | 28.400 | 48.655 | 0 |
| Linux | 1 | Execute 后界→恢复 | 168.480 | 168.480 | 161.576 | 186.937 | 212.852 | 476.950 | 0 |
| Linux | 1 | Reset 后界→恢复 | 16.369 | 16.369 | 15.584 | 18.720 | 30.002 | 97.925 | 0 |
| Linux | 1 | 整次调用 | 294.498 | 294.498 | 291.426 | 319.486 | 406.747 | 622.070 | 0 |
| Linux | 2 | 空回调完成→恢复 | 8.270 | 8.270 | 7.949 | 8.520 | 16.253 | 138.205 | 0 |
| Linux | 2 | 直接提交→工人开始 | 9.372 | 9.372 | 8.093 | 9.058 | 19.887 | 604.819 | 0 |
| Linux | 2 | 直接 SQL 执行 | 268.691 | 268.691 | 265.734 | 288.915 | 355.067 | 894.645 | 0 |
| Linux | 2 | 直接完成→恢复 | 15.865 | 15.865 | 14.927 | 18.279 | 29.039 | 232.545 | 0 |
| Linux | 2 | Execute 后界→恢复 | 191.367 | 191.367 | 173.037 | 250.537 | 570.497 | 1383.174 | 1 |
| Linux | 2 | Reset 后界→恢复 | 19.208 | 19.208 | 15.891 | 27.942 | 48.340 | 696.695 | 0 |
| Linux | 2 | 整次调用 | 333.289 | 333.289 | 298.416 | 437.326 | 828.786 | 1579.675 | 3 |
| Linux | 3 | 空回调完成→恢复 | 8.038 | 8.038 | 7.844 | 8.307 | 15.228 | 59.871 | 0 |
| Linux | 3 | 直接提交→工人开始 | 10.018 | 10.018 | 8.072 | 9.225 | 21.383 | 573.691 | 0 |
| Linux | 3 | 直接 SQL 执行 | 267.893 | 267.893 | 266.906 | 291.589 | 327.460 | 540.980 | 0 |
| Linux | 3 | 直接完成→恢复 | 16.312 | 16.312 | 14.995 | 24.935 | 28.904 | 563.298 | 0 |
| Linux | 3 | Execute 后界→恢复 | 171.573 | 171.573 | 162.700 | 190.665 | 215.828 | 2857.743 | 1 |
| Linux | 3 | Reset 后界→恢复 | 18.006 | 18.006 | 15.626 | 25.488 | 32.641 | 1144.230 | 1 |
| Linux | 3 | 整次调用 | 299.420 | 299.420 | 293.567 | 330.338 | 403.102 | 2990.374 | 1 |

直接路径三段均值分别取同一批请求的提交到工人开始、SQL 执行、完成到恢复；整段均值可由这三项相加，分位数不能相加。原始指标在 `.local/perf-bb07983/windows/mysql-wake-{1,2,3}/`、`.local/perf-bb07983/linux-st/mysql-{1,2,3}/`。

同一直接 SQL 请求的三段均值，单位微秒；整段是三段均值相加，SQL 占比以整段为分母。

| 平台 | 轮次 | 整段 | 排队 | SQL | 完成→恢复 | SQL 占比 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | 1 | 534.555 | 10.832 | 481.500 | 42.223 | 90.1% |
| Windows | 2 | 389.397 | 8.751 | 350.155 | 30.492 | 89.9% |
| Windows | 3 | 548.250 | 10.695 | 494.784 | 42.771 | 90.2% |
| Linux | 1 | 289.804 | 8.424 | 265.891 | 15.488 | 91.7% |
| Linux | 2 | 293.928 | 9.372 | 268.691 | 15.865 | 91.4% |
| Linux | 3 | 294.223 | 10.018 | 267.893 | 16.312 | 91.1% |

<a id="latest-echo"></a>
### 回声（2026-12-11）

提交 `bb07983`，六路均为 1000000 次，`ok=1000000 mismatch=0 rpc_fail=0`。各环境独立串行运行，单位为毫秒和次/秒：

| 环境 | 线程 | 耗时 ms | 次/秒 |
| --- | --- | ---: | ---: |
| Windows | 多线程 | 5656 | 176803 |
| Windows | 单线程 | 7266 | 137627 |
| 远程 Linux | 多线程 | 22556 | 44334 |
| 远程 Linux | 单线程 | 21310 | 46926 |
| WSL | 多线程 | 15832 | 63163 |
| WSL | 单线程 | 4206 | 237755 |

结果在 `.local/perf-bb07983/{windows,linux-mt,linux-st,wsl-mt,wsl-st}/`。

<a id="latest-coro"></a>
### 协程（2026-12-11）

六路各实际挂起、唤醒 100000 条，完成 1000000 条空任务，均 `bad=0`。`live` 是创建到全部挂起，`wake` 是调度到完成，`churn` 是空任务创建到完成；挂起速率按 `10^9 / (live + wake)` 计算。内存是日志 `bytes_per`，单位字节；时间单位纳秒/条。

| 环境 | 线程 | 工人 | 内存 | live | wake | 挂起速率/秒 | churn | 空任务速率/秒 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | 多线程 | 3 | 272 | 432 | 151 | 1715266 | 303 | 3300330 |
| Windows | 单线程 | 1 | 211 | 163 | 88 | 3984064 | 286 | 3496503 |
| 远程 Linux | 多线程 | 3 | 201 | 2254 | 613 | 348797 | 986 | 1014198 |
| 远程 Linux | 单线程 | 1 | 177 | 196 | 68 | 3787879 | 214 | 4672897 |
| WSL | 多线程 | 3 | 201 | 6144 | 145 | 159007 | 245 | 4081632 |
| WSL | 单线程 | 1 | 204 | 74 | 34 | 9259259 | 80 | 12500000 |

<a id="latest-serialization"></a>
### 序列化（2026-12-11）

1000 条协议、每条 128 个 `int32_t`，编码和解码各 10000000 次。Windows 为 Ryzen 7 9800X3D、4700 MHz，MSVC 使用 `/std:c++20 /O2 /EHsc`；编译时间包含环境初始化、生成源编译和链接，不含预编译基础对象。远程 Linux 多线程为 Xeon Platinum 8255C、采样 2494.140 MHz，使用 g++-13 `-O2 -std=c++20 -DNDEBUG`，计时包含生成源及两个基础源编译和链接。不同编译器结果不可直接横比；历史记录的精确编译命令未证实，不直接比较编译耗时。

| 环境 | 方案 | 编译秒 | 编码 ns | 解码 ns |
| --- | --- | ---: | ---: | ---: |
| Windows | 宏字段表 | 44.280 | 1181 | 730 |
| Windows | switch | 80.139 | 1166 | 1191 |
| 远程 Linux | 宏字段表 | 455.58 | 3218 | 1607 |
| 远程 Linux | switch | 2098.59 | 3257 | 577 |

远程多线程首个启动脚本因 CRLF 导致 shell 语法错误，尚未进入测试；修正后协程、回声及宏字段表通过，原始失败保留。单线程结果首次复制因证据文件名带回车失败，重命名该文件后完整复制成功，测试本身没有因此失败。命令和日志在 `.local/perf-bb07983/windows/` 与 `.local/perf-bb07983/linux-mt/`。
