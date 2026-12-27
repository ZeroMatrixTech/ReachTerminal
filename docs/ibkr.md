# IBKR Client Portal Gateway 接入

个人账户使用 Client Portal Gateway 浏览器登录与双重验证，不使用通用 API Key。

## 本机启动

使用 `scripts/provision_gateway.py` 从官方下载的全新 ZIP 建立本机网关目录，步骤见下文。Java 按 `REACH_JAVA_HOME`、本机文件 `.local/gateway-java-home`、系统 PATH 的顺序查找。本机文件只存一行 Java 主目录绝对路径。启动前会执行 `scripts/runtime_guard.py` 和本机网关归属检查。请勿复制其他设备的网关、证书、Java 或配置。

```sh
./scripts/gateway.sh --check
./scripts/gateway.sh
# 在另一个终端启动桌面
./scripts/desktop.sh
```

`--check` 仅检查前置条件，不启动网关，也不判断真实账户登录状态。默认端口为 5000。首次使用需在数据中心保存本机端口和可选的公开 CA。保存时留空会清除现有自定义 CA。

本人在 https://localhost:5000/ 登录并完成双重验证。浏览器的本机证书提示由本人核对处理。
在 ReachTerminal 的数据中心：

1. 点击「IBKR 官方授权」并在本机完成登录。终端每 5 秒复查，最多等待 3 分钟。账户验证通过后如行情未认证，可点击「连接行情（不抢占）」。只有状态已认证、已连接、无竞争且返回可用行情账户后，才显示行情就绪。参见 [IBKR 会话流程](https://www.interactivebrokers.com/docs/web-api/authentication/trading)。
2. 按证券代码或公司名搜索，核对市场和 conid，选择合约。
3. 点击“准备行情”，满足 IBKR 的账户初始化前置要求（账户列表不会返回到前端）。
4. 获取行情与研究指标。首次请求可能只是预热，稍后手动刷新；显示实时/延迟/冻结/未订阅状态及更新时间。
5. 获取近月日线预览。保留供应商时间戳、成交量及可用性代码。

## 只读联调

在源码目录运行以下命令，要求用户工作区后端接口版本至少为 3。

```sh
python3 -B scripts/check-ibkr.py
python3 -B scripts/check-ibkr.py --verify
```

第一条只检查状态。第二条查询 IBM 美股、核对合约类型和美元币种、准备行情、请求快照和近月日线，再读取首个可发现账户的保证金字段。终端输出状态和计数，账户号、报价、金额和令牌不写入诊断输出。脚本固定使用本机用户服务，端口可用 `--port` 指定。遇到测试工作区立即退出。只有显式传入 `--connect-market` 才会在有效 SSO 且无竞争时尝试初始化行情连接。脚本不会登出、导入账本或下单。

若状态接口遇到网关认证检查返回 401，`/api/ibkr/connection` 会返回 `login_required=true`、`upstream_status=401` 和未就绪状态。请从数据中心重新登录。其他接口的 400 仍需按具体路径和上游状态检查。首次快照可能只返回预热信息，参见 [IBKR 快照说明](https://www.interactivebrokers.com/docs/web-api/v1/endpoints/market-data/live-market-data-snapshot)。

## 在其他机器安装

从 [IBKR 官方链接](https://download2.interactivebrokers.com/portal/clientportal.gw.zip) 下载，在本机用下文的安装脚本解包，并安装符合本仓库运行时检查的 Java。也可用 `REACH_GATEWAY_DIR` 指定已安装目录。
按官方网关说明配置自己的 HTTPS 证书。数据中心填写本机端口以及可信证书 PEM；证书应覆盖 localhost。留空表示系统信任，保存空值会清除已有自定义证书。
本仓库不分发官方网关、Java、私钥或第三方数据。

## 已实现范围

- 网关连接设置保存/重新加载、登录与竞争会话状态。
- 证券代码/公司名搜索，conid 绑定的合约详情（兼容 IBKR 文档中 camelCase 和 snake_case 公共字段）。
- 买卖价、最新价、价格变化、52 周区间、平均成交量、历史波动率、股息字段；保留原始单位及 C/H 前缀，缺失值不会补零。
- 一个月、1 日 bar 的历史数据预览。

保证金工作区另行读取券商账户汇总。三大财报使用 SEC CompanyFacts 标准科目子集，宏观工作区使用世界银行年度指标。IBKR 数据覆盖取决于账户与订阅权限，终端不会自动购买行情。

## 数据与安全边界

连接固定 localhost 并固定解析到 127.0.0.1，禁用代理和重定向，严格验证 TLS。没有“忽略证书”开关。只允许明确列出的查询路径及认证状态 POST；不暴露任意代理、下单或收费 regulatory snapshot 接口。

凭据由官方网关管理。连接表单拒绝 API Key、账户密码和私钥。会话 Cookie 只保存在后端内存。连接状态不返回硬件详情或账户列表。保证金页仅在专用账户查询后显示可选账户。

快照与日线是手动查询预览，不写入账本和现有日终报价。日线交易日时区、volumeFactor 和复权尚未标准化，因此不用于账户估值。同一网关请求起始间隔至少 260 毫秒，单次网络超时 15 秒。行情初始化期间按需再次请求账户列表。网关访问和账本读取独立排队。终端不自动登录或接管会话。

## 验证与当前限制

以下是以往验收记录。另见[早期真实网关与分析工作台验收](analytics-2026-12.md)及[当前版本说明](release-0.1.0.md)。

核心断言 81 项、原有 HTTP 回归 42 项通过；隔离的 HTTPS 模拟网关 21 项检查通过，覆盖证书、认证、编码、权限缺失和账本不变性。
2026-10-16，用户本人完成官方网关登录后，已验证真实认证、IBM 跨市场合约搜索、纽约合约详情、延迟快照（含股息、波动率字段）及 21 根近月日线。浏览器已验收搜索、选定合约、快照与日线入口。真实搜索发现 conid=-1 的债券发行人分组，已省略这类非具体合约分组并新增回归断言。模拟结果只用于测试，不能作为市场数据。

官方接口参考：[认证状态](https://www.interactivebrokers.com/docs/web-api/v1/endpoints/session/authentication-status)、[合约搜索](https://www.interactivebrokers.com/docs/web-api/v1/endpoints/contract/search-contract-by-symbol)、[行情字段](https://www.interactivebrokers.com/docs/web-api/v1/endpoints/market-data/market-data-fields)、[历史行情](https://www.interactivebrokers.com/docs/web-api/v1/endpoints/market-data/historical-market-data)。

隔离 HTTPS 回归脚本为 `tests/ibkr_mock.py` 和 `tests/ibkr_gateway_test.py`。必须使用空的临时数据库、独立 REACH_ROOT 配置目录，避免覆盖正常网关设置。准备 fixture 目录并用 openssl 生成覆盖 localhost 的 mock-cert.pem / mock-key.pem，启动模拟网关 `python3 tests/ibkr_mock.py --fixture-dir DIR`（端口5001），再对临时终端运行 `python3 tests/ibkr_gateway_test.py --url http://127.0.0.1:8790 --fixture-dir DIR`。脚本会保存测试证书配置，不能对正常工作区运行。

## 不同设备隔离

网关不可迁移。每台设备独立安装、生成本机证书并本人登录；禁止同步或搬运整个 `.local/`、网关目录、会话 Cookie、证书私钥及 Java 信任配置。Git 仅共享代码，工作区导出仅包含研究数据，不包含网关状态。

后端根据 Linux `/etc/machine-id` 的带用途前缀哈希使用 `.local/devices/<device>/ibkr.json`；配置还校验所属设备。旧的无归属配置不会自动加载。本机网关目录有 `.reach-device.json`，启动脚本拒绝其他设备或没有归属标记的目录。当前机器进行了明确的一次性配置归属，其他设备必须重新安装和配置。

机器身份依赖操作系统 machine-id；克隆系统镜像必须确保各机器有独立 machine-id。这是设备归属检查，不是硬件防篡改证明。新设备禁止直接给搬运来的旧目录重新打标。

在新设备安装时先从上述官方链接下载全新 ZIP，再运行 `python3 scripts/provision_gateway.py --archive /path/clientportal.gw.zip --destination .local/clientportal`。目标目录必须不存在；包含设备归属标记的搬运归档会被拒绝，不能给旧目录重新绑定。随后配置独立的本机证书及 Java，保存本设备连接设置并本人登录。

## 登录、登出和测试隔离

数据中心的“打开网关登录”会在新标签页打开本设备配置端口的官方网关页面。网关进程需已启动；账户登录及双重验证仍由本人完成。

“登出网关”调用 `POST /logout`，仅在 IBKR 返回 `status: true` 时显示成功。登出成功或失败都会清除本地行情准备状态及前端查询缓存；登出期间阻止新查询，较早的未完成查询不能重新填回缓存。网络错误时明确提示远端登出未确认。连接配置和研究数据不会被删除。

运行环境分为 `user`、`demo`、`test`。`scripts/live.sh` 固定 user，默认 `scripts/dev.sh` 为 demo。实际连接的数据库名由 PostgreSQL/libpq 核对：test 必须为 `reachterminal_test_*`，user/demo 禁止使用测试库，user 与默认/命名演示库也互斥。测试与演示网关配置不读取 user 的设备配置；demo 禁止访问网关，test 仅允许 localhost:5001 模拟网关，user 禁止使用该端口。test/demo 不能执行外部 SEC/Alpha 抓取。user 禁止导入带合成演示标识的记录。

所有会写数据的测试统一运行 `python3 scripts/test-isolated.py`。启动器清除真实数据源环境变量，创建独立私有 PostgreSQL 集群、独立 socket/数据库、临时应用根目录、测试证书和模拟网关；结束后停止全部测试进程。测试报告留在忽略的 `.local/test-runs/`。测试脚本即使误填用户地址，也会在只读环境预检后拒绝，不会修改用户配置或登出真实会话。旧的手工测试步骤由此启动器替代。

早期验收记录中，88 项核心断言、28 项网关 HTTPS 检查、42 项核算与导入回归通过。登出只在模拟网关验收，未对用户真实会话执行登出。测试前后用户工作区导出及设备连接配置 SHA-256 完全一致。浏览器已验证登录入口打开正确的本机官方登录页。
