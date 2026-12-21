# 跨平台全量测试操作规程

面向维护者与 AI：按本文件执行，不要另写客户端，不要跳过失败，不要把只编译、WSL 运行或强杀退出算成 Windows 原生测试通过。最近一次结果写在 [lasttesting.md](lasttesting.md)，不要写进本文件。

## 硬性约束

下面这些从 AGENTS.md 移来，跑编译、回归或补用例前先读；后面带编号的各节是具体操作。

第三方测试工具（Redis、编译器、SDK 等）安装在持久目录并复用，严禁把停止进程理解为删除可执行文件、源码安装目录或卸载工具。清理只移除本次测试的临时配置、日志和数据；不要把工具安装在测试临时目录或 `/tmp` 中。缺依赖先核对已有安装及 `--redis-binary` 路径，不要直接重复下载安装。

每次测试前后都把本项目相关进程全部停掉重来，关不掉的直接强杀：按本仓库/本路副本的完整路径或 `.oi-test-owner.json` 归属标记匹配，Windows 记录的 PID 还必须核对进程创建时间；端口、通用脚本名和临时目录前缀不能单独作为归属依据。系统自带同名的 `Registry` 进程不能碰；WSL 只清本项目测试进程，保留用户 6379 上的 Redis。上一轮的残留进程不能带进下一轮。清理用 `python tools/kill_test_procs.py`（并行时加 `--lane`），目录和 WSL 用户参数与矩阵保持一致；清理失败或有残留必须报错，不要另写清理命令。

编译和回归一律交给 subagent 跑，主对话不直接跑矩阵。Cursor 里 subagent 固定用 `grok-4.7-high`（Grok 4.7）。Codex 里固定用 Terra，不用 Astra。这是已确认的长期偏好，不用每轮再问；只有用户要求更换时再确认。实现稳定后默认四路并行验收，按 `docs/testing.md` 第 7 节的范本同时派四个 subagent；subagent 回报每个平台、线程模式和用例的通过、失败、环境阻塞，以及失败日志的关键行。

完整操作规程统一维护在 `docs/testing.md`，跨平台构建/测试/恢复使用 `tools/test_matrix.py`，原生用例入口为 `tools/run_regressions.py`。测试脚本必须留在工程内；报告中区分实际通过、失败和环境阻塞。每次全量四组都通过，把日期、平台、线程模式、通过项数、机器 CPU 型号和实测频率写进 `docs/lasttesting.md` 的「全量」，替换上一次全量记录。不要写进 `docs/testing.md`。只跑了部分用例不要写成全量通过。

有行为的改动，Linux 和 Windows 都要跑。默认还要单线程、多线程各跑一遍，缺一套不算测完。只有改动明确跟线程无关、并且是纯逻辑时，可以不切单线程和多线程；这种例外要在回复里写明。协程、挂起、调度、`Task`、`StartTask`、`co_await`、`yield` 一定涉及单线程和多线程，不能当成纯逻辑跳过。

单线程和多线程指 `ipcclient` 和 `ipcserver`，构建工具同时切换 `webclient`。`logd` 只能多线程。`redisserver` 按它自己的编译选项是单线程。Linux 优先用本机 `.local/linux-hosts.json` 里的远程机器，这个文件不进仓库：4 核那台编译 Release 并跑多线程，2 核那台跑单线程，用户名以文件为准，只走公钥，不把密码写进代码或命令。文件不存在，或里面缺 IP、用户名时，先问用户。用户选择不提供，就改用 WSL，构建目录 `~/CoroStack-build-gcc13`；之后一直用 WSL，直到用户再次明确说用远程机器。Windows 用 `build-win`（Visual Studio 17 2022，x64），同样两种线程模式各编一次。Linux 可执行文件在 `deploy/bin`，Windows Release 在 `deploy/bin/Release`；换平台或换线程模式之前先编出要跑的那一套。单线程和多线程各用各的构建目录：多线程是 `build-win` 或 `~/CoroStack-build-gcc13`，单线程是同级的 `build-win-st`、`~/CoroStack-build-gcc13-st`。不要把同一目录改回另一种线程模式再编一遍。直接运行全量时用 `python3 tools/run_regressions.py --case all --expect-thread mt`，单线程改为 `--expect-thread st`。Linux 无论在远程还是 WSL，都用 `-DOI_IPC_SINGLE_THREAD=ON` 和 `OFF` 各编一次。

`ipcclient` 里四个测试入口都要跑到：`TestEcho`、`TestLog`、`TestRedis`、`TestHold`。开关在 `deploy/config/ipcclient.toml` 的 `[Test]`：`echo`、`log`、`redis`、`hold`。一次只开一个。`TestCoro` 的 `coro` 和 `tools/gen_dispatch_bench.py` 的序列化压力不进 `--case all`。一个月测一次，同一台机器上一次只跑一个，不要并排占满 CPU。结果写进 `docs/lasttesting.md`。

测的是 `logd`、`ipcserver`、`ipcclient` 这三个进程。不要另写一个日志客户端。日志从 `TestLog` 发出，回声从 `TestEcho` 发出。

Linux 产物在 `.local/linux-hosts.json` 指定的远程机器上编、在那台机器上跑；用户没提供地址时改在 WSL 里编、在 WSL 里跑。构建目录是 `~/CoroStack-build-gcc13`，可执行文件在 `deploy/bin`。进程的当前目录必须是某层 `bin`，配置在同级的 `config`。`logd` 读 `../config/logd.toml`，另外两个读 `../config/<名字>.toml`。

跑之前把这三份 toml 拷到临时目录再改，不要改仓库里的那份。日志目录改到 `/tmp` 下面，不要写进仓库。

顺序是先 `logd`（端口 19995），再 `ipcserver`（等到输出 `ipc server listen`，端口 17981），最后 `ipcclient`。

回声看客户端退出码和这一行：`ok` 等于 `[TestEcho].total`，`mismatch=0`，`rpc_fail=0`。

日志看日志服落盘的文件字节，不要只看客户端打印的 `enqueue_rate`。那个数是塞进发送缓冲的速度。端到端用文件字节除以从启动客户端到文件不再增长的时间。文件总量不要超过 10GB，超过 2GB 就停。测完删掉临时日志目录，并停掉这三个进程。

Redis 也单独测。开关是 `[Test] redis`。先起本机 Redis（`maxmemory 1536mb`），再起 `redisserver`（等到 `redis server listen`，端口 16379），最后 `ipcclient`。客户端连的是 redisserver，不是 Redis。看退出码，以及 `redis integrity ok` 和 `redis stress` 那一行里 `bad=0`。测完停掉 `redisserver`。

`TestHold` 的开关是 `[Test] hold`。要同时起 `ipcserver` 和 `redisserver`。看退出码，以及 `hold done bad=0`。

Redis 迟到回包检查保留客户端 2 秒截止时间及上游 3 秒 BLPOP：先断言 BLPOP 在客户端超时且无回执，再提交同连接 PING；poll 队列输出 `hold redis late ping submitted` 后，夹具从独立连接向测试列表 LPUSH，释放上游 BLPOP，要求迟到回包先于 PONG 并检查 PING 成功。夹具还检查释放操作的 Redis 回执及提交标记，不依赖上游墙钟自然超时。

`redis-silent-upstream` 使用真实 Redis 单连接 `BLPOP 0`，观察阻塞客户端并验证原请求超时、配对项清空、旧上游连接消失，后续 INCR 恰执行一次；另核对共享连接仍有活请求时保留该请求，以及下游因额度停读后断连时通过背压超时释放上游、后续写入恰执行一次。

`test_matrix.py --case all` 自动使用 CMake `--clean-first`；定向用 `--clean-build` 可主动清理后编译。 跨源码快照复用外置构建目录做定向验收时，须使用 `--clean-build` 或全新的构建目录，并在运行前核对实际产物对应当前源码。远程同步保留源文件 mtime，更新的源码可能比旧对象文件更早；仅检查源码内容或增量构建成功不能证明产物已更新。`parallel_matrix.py` 的各隔离路始终传 `--clean-build`，同步时 Windows 强制重拷相同时间戳文件，WSL 通过校验和检测内容变化。两种入口的 `--define` 均传给对应平台。`python tools/run_regressions.py --list-cases` 无需启动服务即可列出全量和定向用例及其分类。测试用例名接受 `test-` 前缀，例如 `--case test-log-rotation` 和原有 `--case log-rotation` 等价，旧调用保持可用。

只定向运行的入口为 `web-stop`、`mysql`、`registry-static`、`mysql-wake`、`blocking-wake`、`coro`、`empty`、`hold-blocking`、`hold-timer`、`hold-redis`、`clock-forward`、`clock-back`；三个 hold 子场景已包含在完整 hold，clock 注入通过 Linux `--clock-faults` 运行；`web-stop` 是 Windows 慢读停服诊断，运行 control、idle、stop 各两次，不进全量。全量列表从注册表排除这些明确列出的专项生成。

### 风险覆盖索引

下表描述脚本已有断言，不代表每次运行都覆盖；以各路结果和钩子能力为准。

| 风险 | 入口与可观察断言 | 尚未覆盖或仪器边界 |
| --- | --- | --- |
| 对象跨挂起 | `hold` 检查输出 RPC 16 个等待者、单次提交，以及保留已完成请求时 20 个请求均销毁；迟到回包要求屏障后仍有一个等待并收到自己的标记。 | 仅覆盖构造的交错，不证明任意业务捕获、引用或容器跨挂起安全。 |
| 异常释放 | `hold` 检查 peer finish 异常的 8 个回调、guard 归零及接收异常后的关闭；`web-coro` 等待旧 sink 的取消和释放标记，并在真实 RST 后等待迟到响应 source 的取消和释放标记。 | 普通协程 handler 允许断连后完成；这些断言不覆盖所有异常注入位置和资源类型。 |
| 重复回调、错配 | `hold` 的 RPC race 核对每个标记一次及超时/回复配对；`udp` 检查 1000 条收发、duplicate=0。 | 固定测试时序和数据集无法证明所有网络事件排列。 |
| 停服收尾 | `redis-shutdown` 检查两个等待结果和迟到结果；`web` 检查 keep-alive 停服退出及 EOF/RST、重启健康；Windows 定向 `web-stop` 对正常、空闲、慢读停止各跑两次，慢读核对 9 MiB 正文完整、顺序、无读取错误及进程零退出。 | `web-stop` 当前仅 Windows；真实断电、强杀和所有内核缓冲状态未覆盖，正常重启不能替代原请求结果。 |
| 背压与恢复 | `log-backpressure` 检查落盘内容、峰值限额、暂停和 pending=0；`log-contract` 检查每条接纳/拒绝及恢复后文件 FIFO；Redis 字节/数量限流各有定向断言。 | 慢盘同文正文无法单独证明逐条不丢不重；日志活动会话发送失败与断连竞态、断电持久性未覆盖。 |
| 计时与性能 | `blocking-wake` / `mysql-wake` 用单调时钟采样，同一次请求记录分位、总量和慢样本并校验数值；可选同机 p99 预算。 | 无默认机器阈值；分段依赖测试钩子及单线程构建，多线程可跳过，不同请求或轮次不能相减推算延迟，性能专项默认不进全量。 |

`rpc-ingress` 还启动 `ipcclient --tcp-session-shutdown` 和 `--tcp-session-shutdown-init-failure`：两条真实套接字连接中，一条提前逻辑关闭并保留外部引用，另一条在正常路径收到残帧时请求停服；初始化失败路径在建连后返回错误。分别要求 `tcp shutdown partial=1` / `partial=0`，其余均为 `live=0 removed=2 destroyed=1/2 eof=2 loop=0 bad=0`，验证回调退出后移除会话、外部引用释放前后销毁、对端 EOF 和 loop 收尾。通过标记以当次运行结果为准。

该用例还运行直连待发停服探针：连接尚未建立时提交两个请求并核对等待索引，然后正常请求框架停服。要求完整输出 `rpc pending shutdown dial=-3 queued=2 results=-3/-3 late=-3 submitted=2 drops=2 outputs=734/735 held=0 bytes=0 empty=1 released=1 bad=0`，核对两个等待者得到连接错误、后续登记被拒绝、两个待发帧归还、队列帧数和字节数清零及两个原输出保持不变。原残帧测试从首次发送前计时，在 EOF/RST 后判断总耗时小于 390 毫秒，阈值保持不变；实际结果以当次运行日志为准。

## 1. 范围与通过条件

配置命令行参数检查随矩阵每种线程模式运行，也可定向执行 `python3 tools/test_config_arguments.py --bin-dir deploy/bin`，成功输出 `config arguments PASS`。检查七个程序默认路径和带空格的显式路径实际进入配置解析，检查 ipcserver 旧位置参数及显式配置优先级、缺值与重复参数拒绝，并检查 ipcclient 和 logd 的初始化前探针在配置参数前后均保持原结果。选中路径用无效 TOML 的解析失败消息核验；另在默认配置不存在时用合法配置运行 ipcclient 的 UDP 关闭探针，验证两种参数顺序均能成功初始化和执行。该检查不需要测试钩子。

- Windows 原生 MSVC x64 Release、Linux WSL GCC 13，各运行多线程 MT 和单线程 ST，共四组。
- ST/MT 切换 ipcclient、ipcserver 和 webclient；logd 固定多线程，redisserver/registry 按各自配置单线程。
- `log-output` 检查 debug、info、warning、error 四档过滤，以及无需 logd 的进程内单文件输出；远程协议兼容旧 wire 级别 0 和 1，均按 debug 落盘。单参数覆盖原样百分号、字符串、已有字符串流和自定义类型；多参数覆盖 printf 格式化。流式覆盖操纵符、自定义类型、已有字符串流、过滤时自定义插入调用次数、换行、嵌入 NUL 和插入异常不输出半行；真实 FIFO 背压和 `/dev/full` 磁盘故障检查仅在 Linux 执行。
- `all` 包含 28 项：echo、reset、registry、rpc-ingress、tcp-error-rearm、tcp-close-reclaim、log-rotation、log、log-output、log-backpressure、log-contract、disk-full、redis、redis-limit、redis-shutdown、redis-queue-timeout、redis-silent-upstream、redis-backpressure-bytes、redis-backpressure-count、redis-fairness、hold、multi、local、udp、rpc-admission-count、rpc-admission-bytes、web、web-coro。`local` 使用静态实例配置，`multi` 使用动态注册。数据库场景需另传 `--mysqld`。
- Linux 全量默认运行纯协程 ASan/UBSan 探针；定向矩阵可用 `--asan` 显式运行，探针和其编译到的头文件受插桩，已有静态库不因此重编。探针核对具名值捕获在创建作用域结束及挂起后保持有效，异常完成后调用方观察异常、执行一次且最后引用释放一次。Linux 可额外运行 clock-forward、clock-back；校时故障只影响测试子进程，绝不调整宿主机时钟。
- 必须全部返回 0；不能用删除断言、扩大超时、提高容量或重试掩盖失败。偶发失败保留日志，记录复测结果及根因是否确认。 Windows 单线程 admission 的一次旧产物崩溃及证据边界见 [故障记录](windows-st-admission-20261121.md)。
- 本次源码正在变化时不要声称覆盖了最新版本；核对结果目录的 environment.json、Git HEAD、diff 摘要后再报告。

审查和测试原则：

- 提交说明只是寻找变更的线索；从实际代码出发，沿回调、挂起、复用或重连、清理的执行顺序追到业务调用方，核对事件交错、返回码和输出、资源归属与生命周期。旧会话迟到清理、最后数据与断连同时到达等边界要检查是否影响当前会话和原请求。
- 平台错误域、监听和时序边界不能只凭静态推断；能复现时在对应真实系统上构造触发条件，记录输入、观察到的事件和调用方结果。结论区分代码依据、实测结果与尚未覆盖的条件。
- 测量延迟时使用单调时钟，对同一次请求配对采样，分别统计排队、执行、完成到调用方恢复的时间，并说明样本量和尾延迟；不要用不同请求的时间相减，也不要把静态推断写成实测结果。

协程压力和序列化压力不包含在 `all`。一个月测一次，同一台机器上一次只跑一个，不要并排，它们会占满 CPU。协程压力是 `python3 tools/run_regressions.py --case coro`，开关是 `ipcclient` 的 `[Test] coro`，量级在 `[TestCoro]`，默认 10 万条同时挂起、100 万条创建后立即结束。序列化压力是 `python3 tools/gen_dispatch_bench.py array` 或 `switch`，不进回归进程。程序输出实际 held、wake、done 计数；脚本要求它们分别等于 live、live、churn，工作量和三段单项耗时均大于零，且 bad=0，异常以非零状态退出。结果写进 [lasttesting.md](lasttesting.md)，不要写进本文件。

数据库功能用例 `mysql` 显式运行，不包含在 `all`。矩阵传 `--mysqld <mysqld>`，每种线程模式构建后运行数据库专项；也可用 `tools/run_mysql_regression.py` 单独复现。脚本初始化临时私有 MySQL，运行迁移检查和客户端用例，最后关闭所拥有的服务进程。自测使用仓库预置的 x64 客户端动态 SDK，服务端和命令行客户端需另行提供；外部 SDK 配置见 [数据库构建与初始化](database.md#构建与初始化)。WSL 可使用 apt 的 `mysql-server-core-8.0`、`mysql-client-core-8.0`、`libmysqlclient-dev`，`mysqld` 为 `/usr/sbin/mysqld`；缺 `libaio.so.1` 时将已有兼容库目录加入 `LD_LIBRARY_PATH`。缺依赖、驱动或配置应记录为环境阻塞，不能算通过；端口冲突需换端口重跑并保留失败记录。

MySQL 专项在同一私有实例内先执行绑定参数路径，再重建测试库和相同初始数据，执行实际导出的脚本路径；两路分别运行原有业务断言。两路按原始 SQL 模板、参数顺序、类型和值，以及相同输入的第几次执行配对，并检查生成脚本自身相等。比较逐条语句的返回码、错误阶段及原生错误码、结果行值和 NULL、受影响行数及插入 ID；写入后比较目标表完整行镜像，结束后另比较所有存留表的列与数据。无排序结果按行集合比较；锁等待须在两路分别观察到两个等待者，按预期处理锁冲突及其依赖调度的轮询次数。结果上限、事务和错误路径仍由原有业务断言检查；比较失败不得以运行结束或后续请求成功代替。导出脚本和轨迹包含参数实值，仅用于隔离测试，不写入公开日志。

当前用例的断言索引如下，列出的标记是脚本判定条件，并不表示每个版本或平台已经运行：

- **行映射和解码**：离线核对字段映射、成员选列、参数类型、NULL 和坏值拒绝、PB/JSON 编码及生成 SQL；真库覆盖 29 个持久字段、批量 CRUD、重复键回滚、缺行及坏 blob 失败时输出不变。要求 `mysql cell predicates bad=0`、`mysql row mapping bad=0`、`mysql all field types batch bad=0`、`mysql rows bad=0`。
- **单表查询与写入**：比较、组合条件、参数所有权、空结果与无效字段；排序、分页、投影、计数、存在性和单行结果的断言，以及有条件更新、删除、受影响行数和独立客户端竞争。独立查询夹具校验数据建立及清理；故障断言覆盖非法成员、重复投影、移动后查询及空客户端句柄、解码失败保留输出；关闭移出后的空客户端也检查已转移连接池仍可用。条件写入检查未过滤、排序分页、主键和非法编码拒绝，并核对竞争结果及无关行保留。要求 `mysql typed query bad=0`、`mysql query operators bad=0`、`mysql query failures bad=0`、`mysql query fixture bad=0`、`mysql query writes bad=0`。私有实例持有真实行锁，正式事务先更新一行，再等待锁超时并回滚；通过独立连接读回两行原值，要求 `mysql query lock timeout=1205`。随后确认两个更新都在等待后释放锁，再核对恰有一个成功转换，要求 `mysql query observed waiters=2`。最后两个事务各先写一行并共同等待第三行的共享锁，再触发真实死锁，检查唯一受害者返回 1213、回滚及最终数据，要求 `mysql query deadlock=1213`。
- **关联与分组**：内连接和左连接核对多匹配、缺失右侧及空值区别、整行和投影、筛选分页后的结果及跨客户端拒绝；复合键自连接核对两键同时匹配和无效键拒绝。分组核对分页后计数、有符号求和、溢出保留输出和空输入。要求 `mysql query relations bad=0`。
- **显式事务、原子更新与关联结果分页**：要求 `mysql explicit transaction bad=0`、`mysql atomic field update bad=0`、`mysql joined projection and paging bad=0`。显式事务以独立连接核对物理连接隔离和跨等待连接不变；重复键 1062 前，观察连接的 `FOR UPDATE NOWAIT` 必须先得到 3572，确认目标行已被锁住；失败后立即加锁读取原值 5，证明先前写入已回滚且锁已释放，普通快照读不能代替这个断言。另核对提交、显式回滚、作用域退出释放、旧查询失效和同一事务的并发操作拒绝。
- **SQL 导出**：检查查询、分组和条件写入的 SQL 与绑定参数，以及无效计划生成空 SQL；`ToMySqlScript()` 含参数实值，用独立 MySQL 会话完整执行脚本核对结果，日志不得记录实值。更新和删除脚本会实际改库，只能使用隔离的测试数据。要求 `mysql sql export bad=0`。
- **客户端与诊断**：参数、连接复用和清理、事务及结果上限；影响行数不符时回滚并保留输出。原生 FLOAT 位值、DECIMAL 转换边界和异常值单独检查。脚本还检查 SQL、登录及可选端口拒绝的错误阶段、原生码和脱敏。要求 `mysql transaction affected rows bad=0`、`mysql native FLOAT roundtrip bad=0`、`mysql error handling bad=0`、`mysql done bad=0`；TCP 拒绝诊断只在设置 `OI_TEST_DB_REFUSED_PORT` 时检查。私有实例额外要求 `mysql default_table bad=0`。
- **生成器离线检查**：`tools/test_mysql_export.py` 检查 VARCHAR 边界、PB 定长二进制拒绝、嵌套编码兼容与旧基线、物理表名、版本追加与不兼容变更拒绝，以及无变更重复导出的内容和时间戳。该检查不替代真库迁移。
- **真库迁移**：`tools/mysql_migration_checks.py` 检查逐版本升级、重复执行、新建库与升级结构一致、索引顺序、联合主键、自增与唯一约束；列、主键、索引漂移及重复数据阻止迁移时核对已有数据和未部分新增的列；还检查 `utf8mb4 VARCHAR(16380)` 和实际交付脚本重复导入。成功输出 `mysql migration PASS`。

上述索引描述当前断言，实际运行结果以测试记录为准。数据库用例需要真实服务；仅有生成器测试或 `all` 通过不能代替四路 MySQL 验证。本轮不验收 MySQL 复制与主从切换、部署环境的 TLS 握手及证书轮换；临时单机实例的结果不能推及这些场景。实际运行结果和环境限制另记 [lasttesting.md](lasttesting.md)。

唤醒专项按完整输出行解析每个必需指标，核对样本数、分位数次序、慢样本数与总和的可行范围，以及串行总耗时和均值（允许 0.001 微秒的打印舍入）；零时长子阶段合法。使用 `--artifacts` 时解析值写入对应用例的 `wake-metrics.json`。默认不设机器延迟阈值；同机对照可设置环境变量 `OI_WAKE_P99_LIMIT_US=指标名=上限`，多个指标用逗号分隔，例如 `native_roundtrip=50,trace_total=100`，上限单位为微秒，超限失败。多线程或未启用分段钩子时不生成分段指标，也不能为不存在的指标设预算。

唤醒路径专项只记录单线程结果，连续独立运行三轮并逐轮报告，不合并样本。每轮使用默认阻塞线程池，预热 100 次，再由单个父协程顺序 `co_await` 100000 个空回调；未打点整链仅在循环前后计时，报告总耗时和平均耗时。不能用不同轮次或链长的总耗时相减推算延迟。

分段测量需要启用 `OI_ENABLE_TEST_HOOKS` 的单线程构建，每轮预热 100 次、实测 100000 次，同一请求依次记录提交前、工人开始、工人完成、完成通知发布、poll 接收以及业务协程恢复的单调时钟时间。逐次检查时间顺序和各段之和；完成到恢复从同一个 trace 的工人完成与业务恢复时间逐样本取得，不另跑 100000 次。分别报告每段、完成到恢复及整次请求的样本数、总和、p50、p95、p99 和最大值。多线程构建明确跳过分段采样；未启用钩子的构建仍可运行原有专项，不能将其当作分段测量结果。

同轮另以两个原生线程和项目的 `NativeMutex`、`NativeMutexCond` 按轮次谓词严格交接，预热 100 次、实测 100000 次。协调线程由一次 `RunBlocking` 执行，专用工作线程响应，poll 在等待期间继续运行；分别报告协调线程到工作线程、工作线程到协调线程和往返的样本数、总和、p50、p95、p99 和最大值。两种测量的方向和时间边界不同，应分别报告，不能直接把它们的差值当作框架开销。三轮采用相同机器、构建、线程模式和负载条件，逐轮保留结果及环境信息。

```sh
python3 tools/run_regressions.py --case blocking-wake
```

数据库唤醒用例每次一个在途请求、四个后台工人，预热 100 次后采样 1000 次；需要启用 `OI_ENABLE_MYSQL` 的 Release 产物和可用的 MySQL 服务端，路径按环境填写；普通 `mysql` 功能用例仍需独立运行：

```sh
python3 tools/run_mysql_regression.py --case mysql-wake --mysqld <mysqld> --bin-dir <bin目录> --artifacts <结果目录>
```

数据库测量以直接执行真实 SQL、完成 `Reset` 到协程恢复的时间为主要指标；实际 `Db::Client::Call` 的 Reset 后界到协程恢复时间作为上界，分别报告，不混作同一指标。

阻塞函数回归由 `TestBlocking` 覆盖：128 个后台工作及 64 个共享等待者，核对结果和单次执行。阻塞池按类型隔离，Default 默认 4 个线程、1024 个排队项、1024 个在途。在途上限由 `ConfigureBlockingPool` 的 `iInFlightLimit` 配置，默认 1024，实际取它和线程数加队列的较小值。其他类型须显式配置，各自的队列和在途上限独立。容量检查应区分在途工作与排队项，并覆盖超限拒绝、启动后配置拒绝及停止时排空已接纳工作。新增检查以实际矩阵结果为准，不代表四种构建模式已经通过。

输出引用 RPC 的日常压力由 TestEcho 使用 `Call(req, res)` 覆盖。`TestRpcOutput` 验证输出任务的请求保活、16 个等待者只提交一次、重复等待不重写响应、固定会话、业务错误保留原响应、超时后迟到回包不覆盖新响应。`TestRpcService` 验证命名和分区调用。正常 Hold 必须输出 `hold output rpc shared waiters=16 submissions=1 bad=0`、`hold output rpc direct pinned error late bad=0`、`hold output rpc named any zone shared=8 bad=0`；它们已纳入脚本断言。底层单次等待器的重复等待和异常注入用例仍保留，与输出 Task 可重复等待的语义分开验证。

Hold 的迟到回包检查先让标记 802 的调用超时，再保持标记 803 的调用在途，使用同连接的快速调用标记 804 作为收包屏障。屏障成功后检查仍有一个调用等待，并验证后续回包标记为 803；驱动要求 `hold rpc late overlap barrier=0/804 pending=1 follow=0/803 bad=0`。

正常 Hold 的二进制容器检查覆盖空和非空容器、嵌套容器与 rpcdata、连续流式对象、后续字段、固定黄金字节，以及畸形数量、截断、尾随字节和重复 key 拒绝并保持输出；同时检查数据库 blob 的格式和严格解码。脚本要求 `hold binary container bad=0`。

收包额度与解码预算相关断言（2026-11-25 四路复验：断言本身四路都成立；Windows 多线程整路因 registry 临时目录清理 WinError 5 未通过，见 [lasttesting.md](lasttesting.md)）：

- `BytesStream` 默认每独立帧 64 MiB 逻辑解码预算，RPC 会话取 max(64 MiB, 4 × 帧上限)：按元素对象及变长正文估算，嵌套与多字段累计，读取事务回滚恢复，下一独立帧重置，不是精确 RSS 硬上限。检查小预算边界及 100 万个 int32_t 合法数组。
- 使用 16 MiB 合法编码（count 加恰好 count 个长度为 0 的 rpcdata body）验证内存放大防护；必须读完 count 就因默认预算拒绝，游标仍在 count 之后且原输出完整保留，不能靠坏长度或截断触发失败。另检查小样本恰好预算可解、少 1 字节拒绝。
- 真实 TCP 首读 4 KiB 后按需增长，不预分配整个接收额度；接收额度 6000 字节（非 2 的幂）时容量不越界。另检查缓冲在 6000 容量下删除前缀后压实并追加，内容正确；申请 6001 时拒绝且容量与内容不变。
- 解码预算随帧上限放大：正常 Hold 用 `AllEchoReq.stData.vWords` 发 140 万个 28 字节字符串，帧约 43 MiB（低于 64 MiB 帧上限），按 `sizeof(std::string)` 算出的逻辑计费落在 (64 MiB, 256 MiB)，经 ipcserver `AllEcho` 往返后数量和内容一致。固定 64 MiB 预算时服务端解请求即抛 ParserException，调用拿不到 0。脚本临时把 ipcserver 的 `[Rpc]` 两项字节额度放到 128 MiB，并要求 `hold decode budget scaled words=... charged=... frame=... code=0 bad=0` 且计费、帧大小在区间内。
- 批量 RPC 第二次 Bind 注入失败后，回滚只等待非零 callid 的已登记项；要求原 bad_alloc 传回，首个已提交项正常清理，登记等待恢复基线（本场景归零），而不是只检查后续调用健康。要求 `hold batch bind failure caught=1 registered=1 submits=1 drops=1 elapsed=... bad=0`。

路由与请求生命周期回归也集成在正常 Hold 中：容量策略隔离与真实大包收发、持有租约时不回收/释放后连接状态销毁及重新获取、暂停期间已缓存路由仍可用、未缓存名字超时或在恢复后得到空名单、短暂停后未缓存名字等后台拉取，以及保留已完成任务时请求资源仍被销毁。路由管理器固定为常驻单例，测试同时断言不同策略的连接共用管理器。脚本只在临时配置缩短池空闲时限，并把 `pull_ms` 拉长，避免周期拉取打断用例；通过暂停本次启动的 registry 进程覆盖上述缓存语义，finally 中恢复暂停状态再清理。应用请求仍从 ipcclient 发出，不新增测试客户端。

暂停期间已缓存路由要求 `hold registry pause cached many=3/3 call=0 mark=831 bad=0`。未缓存名字要求 `hold registry pause missing snapshot=0 code=-2 elapsed_ms=` 小于 450 且 `mark=-731 bad=0`。恢复后空名单要求 `hold registry resume missing snapshot=1 empty=1 code=-3 bad=0`（`OI_ERR_CONNECT`）。短暂停预算要求 `hold registry budget miss code=-3 elapsed_ms=` 落在 [500, 2450) 且 `cached=0 mark=841 bad=0`。

`[Test] hold` 仍是一个开关、一次进程。`TestHold::Pump` 按固定顺序调用各主题 mgr，日志标记不变，不另开用例。代码在 `modules/ipcclient`：`TestTimer`、`TestNestedResult`、`TestTaskStart`、`TestTaskShare`、`TestBlocking`、`TestSchedule`、`TestConnect`、`TestAddress`、`TestIsolation`、`TestBackpressure`、`TestRpcOutput`、`TestRpcAwait`、`TestRpcAdmission`、`TestRpcPending`、`TestRpcService`、`TestRoute`、`TestRegistry`、`TestJson`、`TestBinary`、`TestEncode`、`TestHttp`、`TestBudget`。超时、回包撞车和 Redis 迟到回包留在 `TestHold`。

`TestRoute` 覆盖同一池连接断线后连续四次按需重连、出站租约释放时反向 RPC 挂起及成功回包、批量指定分区在整体超时、限流或非法分区时仍返回等长结果。`TestRpcPending` 覆盖 4096 条不同剩余时长的绝对截止时间归桶、乱序短超时不提前触发、极大时长不溢出。脚本强制检查对应标记，反向回包还核对服务端日志。矩阵同时执行禁止多继承扫描及检查器用例；安全测试自动使用矩阵指定的原生 Redis 可执行文件。

`multi` 还检查同进程双监听及动态注册中心重连后的重新登记；`mysql` 检查事务影响行数条件及回滚，要求 `mysql transaction affected rows bad=0`。生成器测试覆盖 RPC 和 notify 登记的增删及业务代码保留。

## 2. 环境预检

仓库路径可以包含空格。以下示例在仓库根目录执行，示例中的用户、构建目录和 Redis 路径按实际环境传参。

Windows：Python 3.10+、Visual Studio 2022 的“使用 C++ 的桌面开发”（MSVC v143 x64、MSBuild、Windows SDK）、CMake。仅有 cl.exe 不够，还要有 MSVC include/lib 与 SDK include/lib。脚本会寻找 PATH 中的 CMake，也能找到 VS 附带的 CMake。配置前检查这几项；缺 CMake、MSVC、MSBuild 或 Windows SDK 时，终端写明缺哪一项和安装步骤，并停止编译。CMake 配置或编译日志里出现找不到生成器、编译器或 v143 工具集时，同样把这段说明打到终端并追加进该步日志。

Web HTTPS 回归需要 `openssl` 命令行工具，用于临时生成 CA、localhost 证书和私钥；Windows 也可复用 Git for Windows 自带的工具。测试结束后清理这些临时文件，不在仓库发布证书凭据。

Linux：优先用仓库根目录 `.local/linux-hosts.json` 里的远程机器。该文件只留在本机，不进仓库，记录每台机器的 IP、用户名、核数和职责。4 核机器编译 Release 并跑多线程，2 核机器跑单线程，登录只用公钥，不把密码写进代码或命令。文件不存在，或缺少 IP、用户名时，先问用户。用户选择不提供，就改用 WSL，直到用户再次明确说用远程机器。从 Windows 同步源码只用 `python tools/sync_linux_remote.py --role mt|st|all`，不要手写 tar/scp；远程登录与矩阵步骤见 `.agents/skills/linux-remote-test/SKILL.md`。WSL 和远程都要有 Python 3.8+、cmake、gcc-13/g++-13、make、已编译的 Redis 服务端，以及 OpenSSL 3.0+ 开发库（TLS 目标需要）。Ubuntu 20.04 自带的是 1.1.1，要源码编到持久目录（本机 WSL 为 `/root/opt/openssl-3.0.18`），矩阵加 `--define OPENSSL_ROOT_DIR=<目录> --define OPENSSL_USE_STATIC_LIBS=ON`；`parallel_matrix.py` 的 `--define` 传给两平台各路。缺 CMake、gcc-13 或 g++-13 时，终端写明缺哪一个以及 apt 安装命令，并停止编译。源码编译 Redis 应使用持久外部依赖目录（例如 `~/opt/redis-7.4.12`），通过 `/usr/local/bin/redis-server` 安装入口复用；默认路径为该入口。禁止把工具装到 `/tmp` 或测试临时目录，停止测试进程时不删除工具安装或源码。路径不存在必须提供 `--redis-binary`，脚本不会下载不明 Redis 二进制。

测试占用本机端口 19995、17981、16379、16380、17990、17992、17993，另有 UDP 17983。测试 Redis 用 16380，不用 6379：Windows 动态端口段可能被 Hyper-V/WinNAT 保留，本机已有的 6379 Redis 也不会和测试冲突。复制出的 `redisserver.toml`、`registry.toml` 由脚本改到 16380，仓库里的配置仍是 6379。运行前脚本探测占用；不杀其他人的服务。同一份工作目录内不要并行；要并行就用 `tools/parallel_matrix.py`，它把工作目录同步成四份（Windows 在 `F:/oi-par`，Linux 在 WSL 的 `/root/oi-par`），Windows MT/ST、Linux MT/ST 各用一份，`--port-offset` 依次为 0、1000、2000、3000，所有测试端口整体平移，互不抢占。同一路副本不能同时被两次 `parallel_matrix.py` 使用：启动前只要所选任一路副本下还有进程，就整次拒绝并列出这些进程，不同步也不杀进程，先用 `python tools/kill_test_procs.py --lane <路>` 清掉再跑：

```powershell
python tools/parallel_matrix.py --windows-redis-binary C:/tools/redis/redis-server.exe --artifacts C:/Users/Admin/CoroStack-test-results/parallel
```

`--lane windows-mt` 之类只跑其中一路，可分给多个 subagent 各跑一路。临时目录前缀带偏移（`oi-regression-p<偏移>-`），每路清理进程只匹配自己那份工作目录和自己的前缀，不要动别的路。每份各自编译、测试，单线程和多线程用各自的构建目录，不把目录改回去重编，也不碰主工作目录的 `deploy/bin`。

Windows 侧测试 Redis 用 Windows 原生 `redis-server.exe`（[redis-windows](https://github.com/redis-windows/redis-windows/releases) 的 msys2 便携包，解压即用，不装服务），`--platform both` 用 `--windows-redis-binary` 指定，直接跑 `run_regressions.py` 时用 `--redis-binary`。不要再用 `--redis-wsl`：WSL 的 localhost 转发和 NAT 内网地址在大块双向流量下都会卡死（纯 Python 收发也复现，64MB 下行只收到 3.6MB 就停住），Redis 回压、hold、registry 会假失败。怀疑链路时先用不经被测代码的探针：`tools/diag/redis_link_probe.py --native <exe>` 或 `--wsl [--host <WSL 地址>]` 测大块 ECHO 和 BLPOP 后 PING；`tools/diag/tcp_bulk.py` 测纯 TCP 下行、上行、双向各 64MiB，输出 `STALL` 即链路问题。Redis 为脚本独立启动的临时实例，内存上限 1536MiB、关闭持久化，绝不借用现有数据库。

## 3. 只编译

不要手写 `cmake`。并行度默认是本机逻辑核数。

```powershell
python tools/build.py
python tools/build.py --mode st
```

Windows 多线程用 `build-win`、单线程用 `build-win-st`，使用 Visual Studio 17 2022、x64、Release。Linux 多线程用 `$HOME/CoroStack-build-gcc13`、单线程用 `$HOME/CoroStack-build-gcc13-st`，使用 gcc-13。`build.py --build-dir` 显式指定时直接使用指定目录，调用方应为两种模式指定不同目录；`--mode st` 同时将 ipcclient、ipcserver 和 webclient 编成单线程，不会自动编回多线程。Linux 产物在 `deploy/bin`，Windows Release 产物在 `deploy/bin/Release`。

WSL 的 clang 严格编译使用独立目录，分别配置单线程和多线程并构建全部目标：

```sh
cmake -S . -B "$HOME/CoroStack-build-clang-st" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang -DOI_IPC_SINGLE_THREAD=ON -DOI_WEBCLIENT_SINGLE_THREAD=ON
cmake --build "$HOME/CoroStack-build-clang-st" --parallel
cmake -S . -B "$HOME/CoroStack-build-clang" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang -DOI_IPC_SINGLE_THREAD=OFF -DOI_WEBCLIENT_SINGLE_THREAD=OFF
cmake --build "$HOME/CoroStack-build-clang" --parallel
```

## 3.1 推荐的一键矩阵

### Windows 原生 Redis 下载

没有本地 Redis 时，从上面链接的项目 Release 下载便携包，解压到仓库外，不注册系统服务。本轮使用 `8.10.3` 的 `Redis-8.10.3-Windows-x64-msys2.zip`，下载及解压示例：

```powershell
$redisTools = Join-Path $env:USERPROFILE 'tools/redis-8.10.3'
New-Item -ItemType Directory -Force -Path $redisTools | Out-Null
$redisArchive = Join-Path $redisTools 'Redis-8.10.3-Windows-x64-msys2.zip'
Invoke-WebRequest 'https://github.com/redis-windows/redis-windows/releases/download/8.10.3/Redis-8.10.3-Windows-x64-msys2.zip' -OutFile $redisArchive
Get-FileHash -LiteralPath $redisArchive -Algorithm SHA256
Expand-Archive -LiteralPath $redisArchive -DestinationPath $redisTools
$redisBinary = Join-Path $redisTools 'Redis-8.10.3-Windows-x64-msys2/redis-server.exe'
python tools/diag/redis_link_probe.py --native $redisBinary
```

本轮下载文件的 SHA256 为 `af16df340525b431e9ec8dabfd625d5e7a233f82805b5418819904ea909c447f`，用于复现文件身份，不代表发布方签名验证。探针仅操作自己启动的实例：核对启动日志、随机密码认证，并按进程句柄关闭；端口已占用就失败，不发送针对该端口的 `SHUTDOWN`。WSL 探针可用 `--wsl --wsl-user root --wsl-binary /usr/local/bin/redis-server`。

### 执行矩阵

Windows 宿主 PowerShell，同一次调用顺序运行 Windows、Linux：

```powershell
python tools/test_matrix.py --platform both --wsl-user root --windows-redis-binary C:/tools/redis/redis-server.exe --asan --clock-faults
```

只跑 Windows：

```powershell
python tools/test_matrix.py --redis-binary C:/tools/redis/redis-server.exe --build-dir build-win
```

只跑 Linux，在 WSL：

```sh
python3 tools/test_matrix.py --build-dir "$HOME/CoroStack-build-gcc13" --asan --clock-faults
```

自定义路径示例：

```powershell
python tools/test_matrix.py --platform both --wsl-user root --linux-build-dir /root/CoroStack-build-gcc13 --redis-binary /usr/local/bin/redis-server --windows-redis-binary C:/tools/redis/redis-server.exe --artifacts C:/Users/Admin/CoroStack-test-results/manual-run
```

矩阵脚本会：记录源码身份 → 在多线程目录配置并编译 → 跑全部用例 → 在同级的单线程目录（目录名加 `-st`）配置并编译 → 跑同样用例 → 可选扩展测试。`test_matrix.py --build-dir` 是多线程的基路径，单线程自动在其目录名后加 `-st`；这与 `build.py --build-dir` 原样使用指定目录不同。不把任一目录改回另一种线程模式。任何一步失败，最终退出码非零。平台间串行运行。

Linux 的 `--asan` 按 `--mode` 对应的构建目录和线程模式执行；`--mode all` 分别检查 MT 和 ST。原生 Windows 不支持 `--asan`、`--clock-faults`，传入会报参数错误；`--platform both` 可将这两个选项传给 Linux 路。默认结果在用户目录 `CoroStack-test-results/<时间>/`，支持 `--artifacts`。不要将批量日志数据提交进 Git。

## 4. 单项复现与断言

建议用矩阵入口，避免误测过期二进制：

```sh
python3 tools/test_matrix.py --case hold --mode all
```

明确已经构建好时，可以直接运行：

```sh
python3 tools/run_regressions.py --case all --expect-thread mt --artifacts /tmp/oi-test-artifacts
```

`all`、`hold`、`udp` 必须带 `--expect-thread st` 或 `mt`，并且和这次二进制的线程模式一致。不带，或者二进制是另一种模式，都算失败。

可定向运行 `--case hold-blocking`、`--case hold-timer` 或 `--case hold-redis`。三项分别只执行阻塞、定时器或 Redis 迟到回包检查；阻塞场景启动 ipcserver，定时器场景不启动其他业务服务，Redis 场景只启动 redisserver 和临时 Redis，三项均启动日志服。端口预检只检查对应服务端口。完整 `hold` 和 `all` 的覆盖保持不变。定向用例检查各自的完成标记和真实结果，Redis 场景也支持 `--redis-timeline --artifacts <目录>`。

定时器定向用例另创建未初始化的独立管理器，检查 `Update` 不改变 tick 和日历快照、`milling2tick(1)` 返回 0；已初始化单例检查整跳和跨跳向上取整，既有回调断言验证实际派发。驱动要求 `hold timer uninitialized update=1 convert=1 tick=0 ticks=0 unchanged=1 bad=0` 和 `hold timer conversion offset=... bad=0`。

定时器停服探针分别覆盖正常运行结束和初始化回调失败：核对未到期回调未执行、捕获与拥有对象释放、借用对象由调用方释放，以及析构时重新登记被拒绝；正常路径 finish 为 1，初始化失败为 0，两路均要求 `bad=0`。这些是用例要求，实际通过情况以当次结果为准。

排查 Hold 的 Redis 迟到回包时，可对本次测试启动的 Redis 开启只读 MONITOR：

```sh
python3 tools/run_regressions.py --case hold --expect-thread mt --redis-timeline --port-offset 2000 --artifacts /path/to/results
```

`hold/redis-timeline.out` 只保留 PING 和测试用 BLPOP 的 Redis 执行时间及上游连接地址；结合 `hold/ipcclient.out` 的超时和耗时检查。MONITOR 记录执行命令，不能证明回包已送达客户端；定位丢包或错配仍需采集代理和客户端收发时间。端口偏移须与该路一致，测试前后按第 7 节清理对应路。

Windows 原生直接运行时，要选择带 exe 的 Release 目录：

```powershell
python tools/run_regressions.py --case all --expect-thread mt --bin-dir deploy/bin/Release --redis-binary C:/tools/redis/redis-server.exe --artifacts C:/Users/Admin/CoroStack-test-results/direct
```

Windows 的日志故障测试和跨日测试要求产物以 `-DOI_ENABLE_TEST_HOOKS=ON` 构建；矩阵默认 Windows 全部开启，Linux 的 `all` 和 `log-rotation` 开启、其他定向项关闭。`--define OI_ENABLE_TEST_HOOKS=ON|OFF` 显式覆盖默认值，生产构建默认关闭。回归夹具直接对实际运行的 `ipcclient` 和 `logd` 执行 `--test-hooks` 查询，而不是依赖 configure 时生成的标记文件：退出码 40 表示关闭，41 表示启用，其他退出码视为查询失败；标准输出仅供诊断。`blocking-wake` 在 ipcclient 启用钩子且为单线程时要求所有 trace 行，关闭钩子或多线程时不要求分段。更改构建选项后须完整构建再运行。

主要成功标记：

- echo：按 `[TestEcho] total` 核对 `total` 和 `ok`（仓库配置为 1000000），`mismatch=0 rpc_fail=0`，连接只启动一次。registry、reset、rpc-ingress 在临时配置中将回声数设为 100，并按该数量核对端到端收发；registry 的直连后备端口故意设错，以验证通过注册发现连接。客户端同时在途的请求数由 `[TestEcho] inflight` 限定（默认 2048），必须低于服务端 `[Rpc] session_max_inflight_count`，否则多线程下会被回 `OI_ERR_BUSY`。
- 收包限额：普通 TCP/RPC 默认 64 MiB + 8（帧正文 64 MiB），按内网可信放宽；对外入口在组件段只配 `max_receive_buffer_bytes` 收紧，帧上限自动减 8。RPC 包含 8 字节帧头，请求和回包两端均检查；首读 4 KiB、按需增长不代表预分配整个限额。`rpc-ingress` 核对超大声明、残包、滴流及合法边界分片，再分两次起 ipcserver：去掉两项限额走默认，恰好 67108872 字节的 Hold 帧必须回包、声明正文 67108865 的包头必须断开，输出 `rpc default receive exact=67108872 over=67108873 PASS`（这次临时放大 `[Rpc]` 字节额度和残包时限）；只配 `max_receive_buffer_bytes = 1048576`，恰好 1048576 字节成功、声明正文 1048569 断开，输出 `rpc configured receive exact=1048576 over=1048577 PASS`。正常 Hold 的 `HoldReceiveLimit` 探针只配 `max_receive_buffer_bytes = 1048576`，要求 `hold receive limit configured receive=1048576 frame=1048568 load=0`，ipcserver 按默认额度收下请求，回包恰好 1048576 字节成功、多 1 字节由客户端断开且输出保持原值（`preserved=1`）。`redis-backpressure-bytes` 的 2 MiB ECHO 不再被接收额度挡住，脚本正常停 redisserver 后要求其输出和日志服落盘都有 `redisserver rejects malformed or oversized command sid=... limit=1048576`。HTTP 使用独立的 `kMaxHeader + kMaxBody` 额度与普通正文 8 MiB 限制，不跟随通用默认值；不能把 HTTP 大包回归改小来适应通用默认值。
- empty：显式 `--case empty` 才跑，不包含在 `all`。仓库配置 `[Test] empty = false`。请求和回复都没有字段。每条协议单独 `StartTask`，在途数由 `[TestEmpty] inflight`（默认 2048）限制。主协程每 1 毫秒 `yield` 一次看完成数，完成数用互斥锁保护。日志只留一行 `empty mode=... total=1000000 ms=... rate=.../s rpc_fail=0`。
- 客户端时限：跑 hold 那套的用例（含 rpc-admission、clock）120 秒，Redis 压力类和 redis-shutdown 20 秒，coro、empty 各 180 秒，其余 60 秒。超时按失败处理并打印客户端输出。
- log：逐条核对实际磁盘记录、字节数和内容；端到端速度以落盘字节除以客户端开始到文件最后增长的时间，不能拿 enqueue_rate 代替。
- redis：`redis integrity ok`、压力统计 `bad=0`；同时验证毫秒 TTL、单次请求等待、脚本隔离、断线、队列超时及限流。
- hold：`hold done bad=0`；覆盖多等待者、异常、RPC 接纳上限、请求生命周期、服务名/分区路由及批量调用。测试脚本额外启动两个 gameserver 分区（1001/1002），不能只起默认 ipcserver 就冒充全量。路由通知和直连 `Notify` 都用 `PeerNote` 的标记让服务端计数，再用 `PeerProbe` 的 `iNoteCount` 查回来：任选、指定分区、负分区、全部、夹未登记分区 1003、不存在的服务名，以及路由断线后不让出立刻再发。直连没连上先发、已连上再发；断线后立刻再发只表示任务已启动，任务报 `code=-3` 且服务端计数不变，重连后再发才送到。
- udp：ipcserver 的 `[IpcUdp]` 和 ipcclient 的 TestUdp，`udp done bad=0`。覆盖系统分配端口、同地址 `OpenPeer` 去重、对端地址、1000 次 RPC、1000 条单向消息不丢不重、60000 字节单个数据报、坏包不断会话（服务端会话数仍为 1）及客户端空闲关闭后重开新会话。回归的临时配置启用 `TestUdp.check_server_idle`，服务端空闲时限设为 1 秒、客户端设为 4 秒：持续收发超过服务端时限检查会话不重复创建，再等待服务端先回收，确认客户端仍打开且下次收发重建服务端会话。标准配置手动运行不启用这项检查。gameserver 分区的 UDP 口改为 0，不和主服抢。
- multi：ipcclient 的 TestMulti，`multi done bad=0`。`[IpcMultiFixed]` 不配 service，写死地址只连一台，实例号 0，没连上就发的调用连上后补发。`[IpcMulti]` 配 service=peerserver，脚本用 17992、17993 起两台同名全局 ipcserver，实例号 1、2，客户端起来前都已登记。覆盖每台各一条连接和建连回调、按实例号调用打到对应服务端、名单外实例号回 CONNECT、CallAny 两台都命中、CallAll 两个结果按实例号排列、CallMany 夹一个不存在的实例号时那一格是 CONNECT、服务端顺着连接反推（请求和 NotifyPeer 各触发一次，核对推送进的是这台的会话）、写死地址 UseAddress 换到 2 号再换回（配了 service 的拒绝，地址没变不断开，IsConnect 为真）。随后脚本杀掉 2 号：断开回调触发，注册表撤掉后名单只剩 1，调 2 回 CONNECT，1 照常；再重启 2 号：名单恢复，自动重连，调 2 成功。`NotifyAll` 按名单每台各收 1 次，`NotifyMany` 跳过实例号 99；2 号回来后关掉会话并立刻再发，重连后送达。不起 redisserver。
- 正常退出必须完成排空和 join。清理超过时限需要强杀，算失败。

## 5. 平台故障注入与清理

日志文件直接位于 `Log.root_path`，文件名为 `<级别>_YYYY-MM-DD.log.txt`。`--case log-rotation`（也纳入全量）需要开启 `OI_ENABLE_TEST_HOOKS`：使用独立日志服的受控时钟从 1 月 2 日前进到 3 日，重启后继续追加，再回拨到尚未创建文件的 1 日；等待对应文件出现后发送，逐条验证 40 条业务标记在对应日期恰好一次，且根目录只有三天的五级文件、没有子目录。

Linux 的日志慢写使用 LD_PRELOAD，写满使用 `/dev/full`；Windows 使用仅测试构建启用的日志写线程钩子，分别延迟写入和注入 ENOSPC，实际网络、队列与错误处理仍走真实进程。注入不运行在 poll 线程。生产构建默认关闭 `OI_ENABLE_TEST_HOOKS`。

Windows 原生进程在隐藏控制台启动，通过专用控制台中断辅助进程发出 Ctrl+C，以验证真实正常退出；不会用 `Popen.terminate()` 的强杀伪装排空成功。Redis 压力测试暂停的是本次创建的 Redis 实例；不会暂停现有服务。

每个用例用系统临时目录的 bin/config/logs。复制配置后修改，不写仓库配置；日志超过 2GiB 立即失败。所有子进程、Redis、暂停状态、HTTP 夹具、文件句柄必须在 finally 清理。失败保留文本输出到结果目录，批量日志数据仍删除。中断或机器重启时，先查明遗留目录和进程归属，再清理，不能按进程名杀全机服务。

## 6. 检查工具与结果交接

```sh
python3 tools/test_field_names.py
python3 tools/format_cpp.py --check --clang-format /path/to/clang-format-18.1.8
/path/to/python-with-libclang tools/check_field_names.py --build-dir "$HOME/CoroStack-build-gcc13" --jobs 4
git diff --check
```

脚本级回归另含 `python tools/test_regression_checks.py`、`python tools/test_preflight_ports.py` 和 `python tools/test_test_safety.py`，矩阵会自动执行。矩阵还执行规范路由的 `agent-route-tests`（`python tools/test_agent_route.py`）和 `agent-route`（`python tools/agent_route.py --check`）两步；Python 低于 3.11 且没有 tomli 时两步打印「跳过」并返回 0，矩阵仍记 PASS，是否真的检查过看该步日志，跳过的一路不算已检查。回归驱动实现在 `tools/regression/`：`runner.py` 是通用流程，`cases/` 是按用例的配置、启动和断言，`ports.py` 持有会被 `--port-offset` 重新绑定的端口常量；命令行入口仍是 `tools/run_regressions.py`。

结果目录包含：environment.json（环境、HEAD、diff 摘要）、matrix.json（每一步命令和退出码）、每一步日志及 summary.json（整体结果）。回归子目录的 plan.json 在端口预检前记录选中用例和全量时的定向清单；results.json 从空列表开始，逐项记录通过、失败或跳过，预检失败不会保留上次的绿色结果。数据库附带静态路由验证的结果位于 `static-route/results.json`；应分别核对它与数据库用例结果。同时运行两端时还有 platforms.json。

矩阵启动时先使旧汇总失效；只有本次所有步骤完成，`summary.json` 才能标记 `passed: true`。中断和配置失败算未通过，检查 `completed` 和异常字段。单线程和多线程各用各的构建目录，不再编回另一种模式；`restore_skipped` 为 true，`restored` 为 false。`--no-restore` 保留但不起作用。`tools/test_matrix_outcomes.py` 用模拟子进程覆盖这些分支，矩阵自动执行。

进程收尾会逐一尝试正常退出；控制台通知失败或超时后，仅强制结束当前用例持有的进程，并继续回收其他进程、关闭输出和保留诊断日志。强制回收仍记为失败，不算正常退出；如果用例本身已有异常，保留原始异常，同时输出清理错误。正常 Hold 回归还会核对路由连接常驻：同一分区始终是同一个发送目标，顺序跟输入分区对应，跨过一次秒更新后指针和会话号都不变，单次和批量回包标记正确，输出 `hold route target stability bad=0`。

交给下一位 AI 时必须列出：实际测试的平台/编译器/线程模式、用的构建目录、结果目录、失败或阻塞项、是否关闭测试注入、是否清理临时数据。缺 SDK、缺 Redis、编译失败或操作被拦截，都只能记录为阻塞/失败；不能写“全量通过”。

## 7. 四路并行的 subagent 提示词范本

进程清理统一用 `tools/kill_test_procs.py`：按本仓库或本路副本的完整路径，以及临时目录中的 `.oi-test-owner.json` 归属标记匹配。标记记录仓库、端口偏移、PID 及创建标识（Windows FILETIME、Linux `/proc` starttime）。Windows 的路径归属还须核对 CIM 快照创建时间，并通过同一进程句柄验证身份、执行终止。端口、目录前缀和通用脚本名都不能单独证明进程归属。WSL 保留 6379，不执行 `wsl --shutdown`；已知属于测试的进程无法检查、清理错误或有残留，必须返回非零。`--dry-run` 只列不杀。

换机器时，清理和矩阵必须使用相同的 `--windows-root`、`--linux-root`、`--wsl-user`；清理旧的无标记实例时，先人工核实归属，不能退回按端口杀进程。脚本安全回归为 `python tools/test_test_safety.py`，矩阵会自动运行。

先由主对话做一次全局清理 `python tools/kill_test_procs.py`，Cursor 里 subagent 固定用 `grok-4.7-high`（Grok 4.7）。Codex 里固定用 Terra，不用 Astra。不用每轮再问；只有用户要求更换时再确认。四个 subagent 同时在后台派发，每个一路，按下表替换范本里的占位符。

| `<LANE>` | `<OFFSET>` | `<OTHERS>` | `<MODE_NOTE>` |
| --- | --- | --- | --- |
| windows-mt | 0 | windows-st / linux-mt / linux-st | 在 F:\oi-par\windows-mt 编译 MT |
| windows-st | 1000 | windows-mt / linux-mt / linux-st | 在 F:\oi-par\windows-st 编译 ST |
| linux-mt | 2000 | windows-mt / windows-st / linux-st | 在 WSL /root/oi-par/linux-mt 编译 MT，Redis 用 /usr/local/bin/redis-server |
| linux-st | 3000 | windows-mt / windows-st / linux-mt | 在 WSL /root/oi-par/linux-st 编译 ST，Redis 用 /usr/local/bin/redis-server |

范本：

````text
你在 Windows 宿主的仓库根目录下跑回归矩阵的其中一路：**<LANE>**（端口偏移 <OFFSET>）。另外三路（<OTHERS>）正由别的 agent 同时跑，绝不能杀或动它们的进程和目录。WSL 里用户自己的 Redis 在 6379，绝不能杀。只跑测试和报告，不要改仓库任何文件，不要 git commit/push。用中文回报。

## 清理（开始前和结束后各做一次，只清自己这一路）
在仓库根目录下执行 python tools/kill_test_procs.py --lane <LANE>，退出码非 0 表示还有残留，把输出报上来。
不要自己另写清理命令，不要按进程名杀任何东西（系统有个叫 Registry 的进程不能碰），不要 pkill redis-server，不要执行 wsl --shutdown。

## 运行
在仓库根目录下用 Shell 把下面这一条命令放后台跑（可能 30-60 分钟）。等待只用 AwaitShell 匹配 `^(PASS|FAIL) <LANE> seconds=`，不要自己拼后台脚本或等待文件，不要中途打断或重启。
python tools/parallel_matrix.py --lane <LANE> --jobs 4 --windows-redis-binary <WINDOWS_REDIS> --artifacts <ARTIFACTS>/par-<LANE>
Linux 两路（linux-mt、linux-st）改跑：
python tools/parallel_matrix.py --lane <LANE> --jobs 4 --windows-redis-binary <WINDOWS_REDIS> --artifacts <ARTIFACTS>/par-<LANE> --mysqld /usr/sbin/mysqld
它会<MODE_NOTE>，跑 test_matrix.py（内部 run_regressions.py --case all）。总日志在 artifacts 目录的 <LANE>.log，结果在 parallel.json，子目录 <LANE> 里有 test_matrix 报告和各用例日志。环境问题导致失败就记录原因，不要改代码绕过。

## 回报
1. 退出码、耗时；
2. 每个用例：通过 / 失败 / 环境阻塞（用报告里的用例名）；
3. 失败用例的日志关键行（bad=、mismatch=、rpc_fail=、超时、断言、崩溃、服务端报错）及日志路径；
4. 前后清理是否完成、有无残留；
5. Linux 路 mysql 三行 bad= 原文：`mysql row mapping bad=`、`mysql rows bad=`、`mysql done bad=`。
只报告看到的证据，不要猜。
````

## 8. 断连与背压边界回归

- `TestRoute` 的 `hold pooled reconnect bad=0` 必须在主动断开后不 yield、不等待清理，立即向同一个 `RpcSender` 发 RPC，验证排队重连后回包标记正确。
- `hold route backpressure status bad=0` 按这条路由连接的 `RpcRoute` 发送预算构造刚好超预算的包：已连接发送，以及断开后先暂存、建连后再补发，都返回 BUSY，背压不换会话，随后的小请求仍可成功。`TestBudget` 同时检查满载返回 BUSY、关闭返回 CONNECT。
- `TestRpcPending` 的 `hold disconnect drain calls=4096 bad=0` 跨 64 个分片及固定大小批次清理 4096 项，首个完成回调注入 bad_alloc，验证其他回调继续、结果全部为 CONNECT、保护计数归零、等待索引恢复基线。清理本身不动态扩容；该注入发生在完成回调，不是全局内存耗尽模拟。
- 以上均由常规 `--case all` 的 Hold 触发，并由回归脚本断言。


## 9. Redis 类型化单 key 命令回归

常规 TestRedis 完整性测试及压力测试使用标准命令接口，原生 CallRedis 保留给 PING、Lua 和协议/状态隔离探针。强制标记为 `redis typed commands string rpcdata zset bad=0`，覆盖二进制 key/value、空字符串/缺失值、WRONGTYPE、rpcdata 正常/损坏、集合中途解码失败不覆盖原输出、hash rpcdata、排序集合正反序/分数/更新计数、NaN 拒绝和共享 Task 重复等待。同步压力线程同时覆盖 string 与 rpcdata 存取。所有标准命令只使用一个 key，不以批量多 key 指令代替逐条调用。


Redis 类型回归还必须确认 `redis typed collections string rpcdata bad=0`、`redis typed native ping lua scalar array rpcdata bad=0` 和两个 `redis typed sync id=0/1 bad=0` 标记。覆盖 string/hash/list/set/zset 常用读写/计数/删除，空值与错误类型，Lua 返回整数/布尔/字符串/数字字符串/数组/rpcdata、Lua 错误与 nil、整数溢出和结果形状不匹配；所有失败保持原输出。同步线程覆盖 PING、Lua、字符串、rpcdata、列表、hash、set、zset 与分数。Lua 脚本若需访问存储，只显式声明一个 key；不新增隐式多 key 用例。

新增五类单 key 命令的 TestRedis 回归要求 `redis expanded five types bad=0`，覆盖条件写、增减、批量与空参数、二进制字符串、rpcdata、带 nil 的 HMGET/ZMSCORE、正反范围及弹出删除。HSCAN、SSCAN、ZSCAN 累积到游标为零，不假定 COUNT 指定返回数量；同步压力线程也检查 optional 及三种扫描的 rpcdata 解码。

Redis 断言按每条命令分别等待、检查返回值和输出，失败日志包含检查行号。GCC13 下复合多 await 条件复用输出曾造成 6 个集合断言失败，布尔位数组代理曾在读取时崩溃；不要通过减少断言或跳过 Linux 消除此类失败。成员批量判断使用 0/1 整数数组，原生类型化调用也拒绝 vector<bool>，布尔标量仍支持。



## 10. 原始异常日志回归

`redis`、`rpc-ingress`、`hold` 三项增加 `diagnostic original errors persisted <case> PASS` 标记。测试通过正常退出排空日志服后检查真实 error 文件，不能只检查客户端打印：

- Redis 检查 Lua 原始错误和 WRONGTYPE 的终端记录，并检查 Lua 错误及请求/会话/命令信息已落盘；原有标准返回码和输出不变断言继续执行。
- RPC 入站测试逐个把四个执行中准入限额设成字符串，要求启动返回 `OI_ERR_INVALID_ARGUMENT`、诊断含对应配置键且没有进入监听；再检查重复登记和组件初始化返回错误码时均以 `OI_ERR_FAIL` 正常退出；再在同批发送半读的单向帧、含损坏嵌套字段的请求和正常请求；每会话在途上限为 1，检查错误回执、额度归还和后续帧，再恢复上限运行回声。确认解包阶段、会话、协议号、调用号和 ParserException 已落盘；IO 解包的任务号为 0。
- Hold 触发 handler 异常和响应序列化异常，确认两种原始异常消息与调用上下文已落盘；失败不覆盖输出，后续请求正常恢复。另覆盖诊断文本的换行、NUL、反斜杠转义、百分号原样保留和 4096 字节截断边界。

Hold 二进制容器检查还覆盖嵌套结构、结构数组和结构字典的固定字节、嵌套异常后的外层读取上限恢复、半读帧跳到下一帧，以及重复字段、未知字段和损坏容器。

上述检查复用现有模块与开关，纳入 `--case all`，Windows/Linux 单、多线程均需执行。它们验证正常日志管道可落盘，不代表日志服断连、磁盘损坏或进程被强杀时仍保证日志持久化。



## 11. 直连背压、客户端解包与 Redis 上游断连回归

普通 Redis 用例另启用临时 `Regression.redis_send_budget=true`，只将该客户端的 `max_send_queue_bytes` 设为 1MiB。循环 8 次在先发小请求之后分别通过原生回执、类型化输出接口拒绝 2MiB 请求，再发送小请求；检查 16 次拒绝均为 BUSY、失败不覆盖输出、16 次小响应内容正确、连接未重建、等待项清零。通过标记为 `redis send budget rejected=16 recovered=16 pending=0 bad=0`，并检查 `stage=send` 的容量错误原因已由日志服落盘。

`redis-shutdown` 临时配置的请求超时为 10 秒，避免 Windows 启动控制台通知辅助进程时先触发原来的 300ms 请求超时；仍要求停服唤醒为 Disconnected、停止后新调用立即失败、等待项清零，并保留通知后的 3 秒退出时限。短超时正确性由独立 `redis-queue-timeout` 用例验证，不把 Timeout 当作停服成功。

- `TestBackpressure` 输出 `hold direct backpressure queued=... direct=... pinned=... closed=... bad=0`：常驻测试管理器使用 256 字节真实会话发送预算，超过预算的请求分别在建连前排队、已连接直发和显式 sid 路径返回 BUSY，输出保持原值；小请求正常完成，关闭后的显式 sid 调用返回 CONNECT。
- `Regression.encoding_failure` 的现有服务端注入同时支持合法外层回执中的损坏字段体。`TestEncode` 检查客户端返回 FAIL、输出不被半包覆盖、后续正常请求成功，并输出 `hold client malformed response sid=... bad=0`。驱动核对日志服 error 文件中的 `decode_response`、实际来源 sid、调用号、协议号和原始 ParserException。
- 普通 Redis 用例的临时配置启用 `Regression.redis_upstream_disconnect`。TestRedis 启动阻塞请求并通知既有驱动，驱动仅通过自己持有的进程句柄终止本次 Redis，然后复用持久可执行文件重启；不按进程名或端口杀服务、不删除安装。等待请求失败且输出不变，代理自动重连后 PING 返回 PONG，输出 `redis upstream disconnect recovery bad=0`。驱动还核对日志服落盘记录的上游地址、非零错误状态和原始 hiredis 原因。

全部纳入现有 `--case all` 的 Hold / Redis，用已有模块及开关复测，不新增独立客户端。Windows/Linux 单、多线程各跑完整矩阵；故障注入只影响本次独立 Redis，不操作用户 6379 服务。

## 12. 阻塞工作管道回归

阻塞池线程访问回归用同步具名函数调用会话管理器发送、会话发送及发送许可入口：单线程构建要求发送、连接启动、监听、UDP 对端创建、重连、路由通知、会话关闭、注册发现、Redis 同步调用及定时器操作返回 `OI_ERR_WRONG_THREAD`，并检查 UDP 对端输出参数、发送队列、事件掩码和已登记定时器不变、被拒绝的定时器闭包已释放；多线程构建核对空路由、空负载发送及入队行为。正常线程检查发送和定时器返回 `OI_OK`，未登记定时器返回 `OI_ERR_NOT_FOUND`。Redis 单线程模式还从阻塞池工作线程检查同步调用被拒绝，保留 poll 线程同步收发验证。随后原有管道、定时器与 RPC 检查继续验证 poll 活性。驱动检查 `hold blocking access bad=0`。

`TestBlocking` 通过 `uv_pipe` 创建阻塞管道，在后台普通同步函数中调用 `uv_fs_read`；后台回调只执行普通同步代码，不调用 `co_await`、`StartTask` 或其他框架协程接口。空管道读开始后，前台协程计时 200 毫秒并完成真实 RPC，确认写入前读尚未结束；随后向管道写入 `pipe-ok`，等待读取结束并检查内容与返回码。异常和写入失败路径也要释放读端并等待后台结束。另以固定种子 20261110 在前台生成 1–20 毫秒延迟，128 个后台任务分别同步等待并返回不同值，按提交顺序核对 WhenAll 结果，不要求实际完成顺序必须变化。驱动强制检查 `hold blocking delay seed=20261110 min_ms=1 max_ms=20`、`hold blocking read started=1 timer=1 rpc=1 early=0 content=1 bad=0`，以及 `hold blocking tasks=128 waiters=64 runs=1 bad=0`。

回归脚本必须使用未启用 `-O` 的 Python 运行，避免跳过断言。`disk-full` 仅在日志服非零退出且记录 `fwrite`、`fflush` 或注入的写盘失败时通过；RPC admission 分别核对第 0、1、2 轮的结果。

矩阵执行脚本级回归检查、构建命令和远程同步测试；配置宏编译探针仅在 `--case all` 时执行，定向用例不重复编译探针。

`web-coro` 使用独立临时配置启动专属 Redis、redisserver、ipcserver 和 webserver，不连接注册表。慢查询等待真实 Hold RPC 与 Redis PING 时检查 health 先返回，再检查同连接流水线的响应顺序和请求断开后新连接的响应，并等待旧处理协程完成。各查询成功必须返回原请求文本。

同一用例用独立于服务端帧库的真实 TCP 对端检查 WebSocket：鉴权拒绝和错误版本、握手与首帧同批到达、分片与 ping、空消息和二进制回声、4 KiB 发送队列下三条 1 MiB 消息的顺序与内容、正常关闭，以及发送和接收中途 RST 后原连接的接收与发送错误；另验证新连接可用。HTTP 状态检查覆盖 201、429 和自定义 499 的状态与原因短语。通过标记以当次实测为准。

队列边界场景分别填满 4 MiB（四条 1 MiB）和 128 条消息，检查接纳内容与 FIFO；发送满额后的额外消息必须返回 `OI_ERR_BUSY`，对端读完后只重试一次并确认没有重复。接收侧在 handler 暂停消费时先用 ping/pong 确认帧已解析，恰好满额须完整按序交付，再多一条须以 Close 1009 结束；分片消息超过 1 MiB 也须返回 Close 1009。通过标记为 `websocket queue PASS`。

该用例还以真实时间验证跨进程 Redis 登录锁：续期间隔 1 秒、单次租期 10 秒、最长持锁 30 秒；采样 Redis TTL 核对续期和绝对截止，另一进程在截止后获得锁，原 handler 等待约 60 秒后恢复，检查其迟到释放没有删除后继持有者的 key。此场景本身约需 60 秒，不能以缩短等待或后续请求健康代替这些断言。

`web` 的持久连接还按顺序验证 204 空正文、带非零 Content-Length 的 304 空正文、103 后的 200 正文以及下一次 200 的不同正文；夹具核对四个请求顺序及同一真实连接。

`web` 客户端逐字节核对 8 MiB 正文的四种传输方式：固定长度、每块 512 字节、每块 4096 字节和单块 8 MiB。分块正文超过上限一字节时，原请求应返回协议错误和空正文。

`web` 另检查分段请求头、同连接连续请求、二进制 chunked 上传及大响应完整刷新后关闭连接，以及 HTTP 错误后新连接仍可用。

阻塞池线程直接登记 poll：已绑定的 UDP 描述符在多线程返回成功、无效描述符返回 SOCKET 错误；单线程两者均返回 WRONG_THREAD，有效描述符仍归通道持有。驱动要求 `hold blocking poll register bad=0`。

UDP 双对端回归同一客户端口并发向服务端和自身发 RPC，核对两边看到相同源端口；关闭自身会话后远端仍能收发，再用新会话号重开并收发。驱动要求 `udp peers parallel=1 source=1 remaining=1 reopen=1 bad=0`。

Poll 注销回归先向已绑定 UDP 套接字发送数据，再同时登记读写；读回调中注销并交回描述符，检查注销后没有写或关闭回调，原描述符仍可发送并收到完整数据。驱动要求 `hold poll unregister read=1 write_after=0 close_after=0 reused=1 bad=0`。

UDP 排队回归以两个真实本地接收端区分目标：在同一 poll 回调中交错提交不同长度的数据报，逐端按顺序检查包界；另在同一回调内先提交旧包、关闭并重开会话，检查旧号拒绝、新包到达且旧包未到达。独立管理器使用正常空闲时限，并记录旧包观察段实耗；单独设置 4 字节队列额度，核对首包入队、次包 BUSY、实际写出后恢复。多线程另由两个同步起跑的线程各向不同 sid 连续发送 16 包，逐端检查原始顺序、内容和重复；单线程不启动后台发送线程。源端口由已有 source 断言单独验证。

UDP 退出回归在独立客户端进程真实绑定后停止 poll，要求实际 loop 关闭返回 0；另在单线程专用子进程登记通道后由后台线程销毁，要求 fatal 诊断及非零退出，多线程明确跳过该负例。阻塞回归检查管理器 FIFO 类型和 `fifo` 名称映射，唤醒延迟定向用例仍单独执行。

UDP 数据报上限边界：IPv4 下 65507 字节入队后必须完整收到，65508 字节在入队前返回 `INVALID_ARGUMENT` 且不产生数据报。驱动要求 `udp datagram max=0 over=-6 received=65507 bad=0`。

阻塞回执与 poll 唤醒的批量边界：后台线程一次投递 10000 个 poll 回调，全部执行完才通过，验证 FIFO 唤醒只在队列由空变非空时写一个字节也不丢投递。驱动要求 `hold poll wake burst posts=10000 done=10000 bad=0`。

Poll 退出返回值边界：loop 上保留一个不属于通道 watch 的活跃句柄时，`StopAndJoin` 必须返回非零并在标准错误记录 `poll loop close failed`，调用方据此判定退出不完整。驱动要求子进程输出 `poll loop busy code=` 且 `bad=0`。

