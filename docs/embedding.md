# 把 libyagp 嵌入 Windows 程序

`yagp_cli` 是带托盘的独立程序。`libyagp` 在调用方进程里创建自己的透明顶层窗口。宿主拥有 UI 线程、消息循环、日志和存储策略。角色包与 Lua 脚本可以在两种环境复用。

## 安装与链接

在仓库根目录的 PowerShell 里执行以下命令，构建 x64 Release SDK 和使用它的[独立示例工程](../example/CMakeLists.txt)。

```powershell
cmake --preset release
cmake --build --preset release
cmake --install out --config Release --prefix out/sdk
cmake -S example -B out/consumer -A x64 "-DCMAKE_PREFIX_PATH=$PWD/out/sdk"
cmake --build out/consumer --config Release
.\out\consumer\Release\host_dll.exe .\example\legacy-demo\desktop.compose 12000
```

| 方式 | CMake 目标 | 宿主需要的文件 |
|---|---|---|
| 动态 | `YAGP::shared` | `include/yagp.h`、导入库 `lib/libyagp.lib`，运行时把 `bin/libyagp.dll` 放在宿主旁边 |
| 静态 | `YAGP::static` | `include/yagp.h`、`lib/libyagp_static.lib`，MSVC 使用匹配的静态 CRT，Release 用 `/MT`，Debug 用 `/MTd` |

```cmake
find_package(YAGP CONFIG REQUIRED)
target_link_libraries(my_program PRIVATE YAGP::shared)
```

静态目标自动传递 `YAGP_STATIC` 和 Windows 系统库。手工链接时需要自行定义该宏，系统库见根目录 CMake 中的 `YAGP_SYSTEM_LIBS`。静态包已合并 Lua、giflib、libyaml 和日志库。宿主自己也链接这些组件时，可选 DLL 隔离符号。发布时附带 `share/yagp` 下的许可证和声明。

### ABI 兼容性

当前为 ABI v2。请一并更新头文件、静态库或导入库和 DLL，并重新编译宿主。传入结构体前先检查 `yagp_abi_version() == YAGP_ABI_VERSION`。所有公开结构体先清零，使用 MSVC 默认对齐。

从 v1 迁移时，原来接收路径的 `yagp_load` 和 `yagp_load_compose` 调用可以直接改名为 `yagp_load_file` 和 `yagp_load_compose_file`。`yagp_replace` 和 `yagp_set_script` 现在接收 `const YagpAsset *`，后者传 `NULL` 表示解绑。存储回调使用的素材和包标识也改成了逻辑名称。

## 从内存或文件加载角色

| 宿主已有的数据 | 调用 | 释放时机 |
|---|---|---|
| GIF、PNG、JPEG 编码字节，可选 UTF-8 Lua 和具名 GIF 片段 | `yagp_load(engine, &character, &id)` | 调用返回后可释放宿主缓冲区 |
| 成员数组、位置、缩放和跟随关系 | `yagp_load_compose(engine, &group)` | 调用返回后可释放整个数组及素材 |
| 需要先检查或复用文件内容 | `yagp_read_file` 或 `yagp_parse_compose`，再调用上面的加载函数 | 用完分别调用 `yagp_free_asset` 或 `yagp_free_compose` |
| 只需要从文件直接启动 | `yagp_load_file` 或 `yagp_load_compose_file` | 临时对象由库释放 |

### 宿主直接提供数据

```c
static YagpResult load_memory(Yagp *engine, const void *gif, size_t gif_size,
                              const void *walk, size_t walk_size, uint64_t *id)
{
    const char lua[] = "assert(yagp.clip('walk', 'walk.gif'))";
    YagpAsset clip = {walk, walk_size, L"walk.gif", NULL};
    YagpCharacterData pet = {
        {gif, gif_size, L"pet.gif", NULL},
        {lua, sizeof(lua) - 1, L"pet.lua", NULL},
        &clip, 1
    };
    return yagp_load(engine, &pet, id);
}

static YagpResult load_pair(Yagp *engine, YagpCharacterData first, YagpCharacterData second)
{
    YagpMember members[2] = {0};
    members[0].character = first;
    members[0].has_position = 1;
    members[0].x = 320;
    members[0].y = 240;
    members[1].character = second;
    members[1].leader = 1;
    YagpComposeData group = {L"pair", members, 2};
    return yagp_load_compose(engine, &group);
}
```

- `YagpAsset.data` 与 `size` 表示原始编码字节及其字节数。图片上限 256 MiB，Lua 上限 1 MiB。Lua 可以带 UTF-8 BOM，无需结尾的 NUL。宿主自建对象的 `file` 必须为 `NULL`。
- 主素材和脚本名称可省略，默认是 `main` 和 `script.lua`。只提供脚本名 `L"builtin:patrol"` 可启用内置脚本。每个角色可以提供最多 256 个具名 GIF 资源，Lua 按需注册片段。资源名使用相对名称，忽略大小写和斜杠方向，重复名称会返回 `YAGP_INVALID`。纯内存角色只查自己的资源表。
- 每个组可包含 1 至 128 个成员。`leader` 为 0 表示独立角色，1 表示跟随数组的第一个成员，依此类推。不能自指或多层跟随。`scale_pct` 为 0 时按 100% 显示，也可指定 5 至 250。`has_position` 为 0 时自动定位。
- 组成员创建或绑定失败时整组回滚。Lua 在成员和关系就绪后启动，单个脚本出错会保留角色并标记 `script_failed`。

### 文件工具和一步加载

```c
static YagpResult load_package(Yagp *engine, const wchar_t *path)
{
    YagpComposeData group = {0};
    wchar_t error[512];
    YagpResult r = yagp_parse_compose(path, &group, error, 512);
    if (r != YAGP_OK) return r;
    r = yagp_load_compose(engine, &group);
    yagp_free_compose(&group);
    return r;
}

static YagpResult replace_image(Yagp *engine, uint64_t id, const wchar_t *path)
{
    YagpAsset asset = {0};
    YagpResult r = yagp_read_file(path, &asset);
    if (r != YAGP_OK) return r;
    r = yagp_replace(engine, id, &asset);
    yagp_free_asset(&asset);
    return r;
}
```

`yagp_read_file` 和 `yagp_parse_compose` 可在创建引擎前或后台线程上调用。清单解析器读取成员的主素材和 Lua，解析跟随关系，返回可直接加载的对象。错误缓冲区的容量以 `wchar_t` 为单位，可传 `NULL, 0`。将对象投递给 Dispatcher 时要保留到任务执行完毕，或在任务的 `release` 中释放。提交失败时由宿主释放。

只释放文件工具返回的原始结果，每份结果释放一次。组内成员和素材由整个组拥有。若需调整某个成员，可把成员数组浅拷贝到宿主自己的数组，修改后在释放原组之前加载。普通宿主缓冲区由宿主管理。

`yagp_load_file(engine, image_path, script_path, &id)` 和 `yagp_load_compose_file(engine, manifest_path)` 在所属线程同步完成读取和加载。文件路径用 UTF-16。主素材来自文件工具时，Lua 先查显式片段表，再按需查主素材目录下的相对 GIF，`YagpOptions.cache_dir` 也只对文件素材生效。嵌入侧的 `yagp_reload` 重新执行加载时保存的脚本。需要采纳磁盘上的修改时，重新读取文件并调用 `yagp_set_script`。CLI 的重载仍会从磁盘读取。

## 谁驱动窗口

完整可运行代码见 [host.c](../example/host.c)，函数签名见 [yagp.h](../include/yagp.h)。推荐在宿主清单里启用 [PerMonitorV2](../app.manifest)，让插件和主程序一致地使用物理像素。

1. 在拥有窗口的 UI 线程调用 `yagp_create`。选项结构先清零，可以直接传 `NULL`。每份链接进来的库同时允许一个活动引擎，第二次创建返回 `YAGP_BUSY`。一个引擎可以管理多个角色。
2. 选择上面的数据对象接口或文件快捷接口。嵌入时可重复加载同一个角色包，每份实例的角色 ID 独立。常驻托盘程序沿用同一个目录只导入一次的规则。通过 `yagp_list` 的 `script_failed`、`notify` 和 `log` 定位脚本错误。
3. 正常分派 Win32 消息，调用 `yagp_update`，然后用 `MsgWaitForMultipleObjectsEx` 同时等待消息、`yagp_wake_handle` 和 `yagp_next_timeout` 返回的毫秒数。超时值为 `UINT32_MAX` 时可以一直等待。宿主借用唤醒句柄，无需重置或关闭。已有 GUI 框架也可以将这些唤醒请求转发到自己的 UI 线程。引擎按需计算下一次截止时间，高精度可等待定时器由 CLI 自行管理。
4. `yagp_list(engine, NULL, 0, &count)` 返回所需容量。填充时缓冲区太小会写入能容纳的记录，返回 `YAGP_FULL` 和实际总数。窗口句柄仅用于观察。操作使用记录的 `id`，由引擎负责移除和销毁。`hitbox` 是相对于角色位置的 `x, y, w, h`。
5. 跨线程退出用 `yagp_request_stop`。下一次 `yagp_update` 完成关闭并返回 `YAGP_CLOSED`。也可在 UI 线程直接调用 `yagp_stop`。关闭会清理窗口、等待后台线程并取消待执行任务。宿主等所有投递线程离开后，在 UI 线程调用 `yagp_destroy` 释放句柄，然后才能卸载 DLL。库不会向宿主发送 `WM_QUIT`。

缓存线程在解码帧之间和写盘前检查取消。媒体线程在采样步骤之间检查停止请求。正在进行的系统调用、文件 I/O 或单帧解码仍可能阻塞关闭。等待工作线程退出后才能安全卸载 DLL，关闭耗时没有硬上限。

## Dispatcher

`yagp_check_access` 判断是否在引擎所属线程。`yagp_post` 与 `yagp_invoke_async` 可以在任意线程调用，在 UI 线程也只排队。后者额外给出完成回调。其他角色、状态和脚本操作均由所属线程执行。

```c
static YagpResult finished(Yagp *engine, void *user)
{
    (void)user;
    YagpResult r = yagp_set_state(engine, "build.status", "finished");
    if (r != YAGP_OK) return r;
    return yagp_emit(engine, "build.finished", "ok");
}

static YagpResult from_worker(Yagp *engine, YagpCompletion completion)
{
    YagpTask task = {finished, NULL, NULL};
    return yagp_invoke_async(engine, task, completion);
}
```

- ConcurrentQueue 使用一个受锁保护的生产者令牌，按接受顺序执行。每次更新开始时最多取 64 项。回调中新投递的任务留到下一轮。长耗时工作应留在后台线程。
- 默认上限 1024 项，可通过 `queue_limit` 修改。队列满或暂时无法入队时返回 `YAGP_FULL`。停止接受后返回 `YAGP_CLOSED`。提交失败时宿主自行释放上下文。
- 提交成功后，上下文必须保持有效直到完成。任务正常结束时完成回调拿到返回值，尚未开始的任务关闭时得到 `YAGP_CANCELLED`。若有 `release`，它在完成回调之后执行一次。上述回调都在 UI 线程执行。C ABI 回调不能向外抛异常。
- 任务内可以调用角色和状态接口。递归更新、直接销毁和直接停止返回 `YAGP_BUSY`，可改用 `yagp_request_stop`。日志、通知、存储和存储 ID 回调应迅速返回。引擎处理窗口输入或同步调用 Lua 时，宿主窗口可能收到 `WM_CAPTURECHANGED` 等同步消息。此时即便 `yagp_check_access` 为真，重入更新、查询角色列表、修改角色、停止或销毁也会返回 `YAGP_BUSY`。用 `yagp_post` 延后操作，等待外层调用结束后再驱动更新。

## Lua 如何获得信息

```lua
yagp.on("host", function(e)
  if e.name == "build.finished" and yagp.host_state("build.status") == "finished" then
    print(e.data)
  end
end)
```

事件名和数据用 UTF-8。`yagp_set_state` 复制值，传 `NULL` 删除，键最长 256 字节。`yagp_emit` 同步通知正在运行的脚本，Lua 看到的字符串由 Lua 持有。先改状态再发事件，处理器就能查到最新值。脚本重载可以查询当前状态，历史事件不会重放。隐藏、暂停、作为 follower 的角色不接收这些事件。

| 查询 | 可选订阅 | 数据和限制 |
|---|---|---|
| `yagp.windows()` | `windows_changed` | 按前后顺序返回最多 128 个普通应用窗口，约每秒最多取样 15 次。过滤工具窗口、隐藏窗口和引擎浮窗。 |
| `yagp.local_time()` | `minute` | 本地年月日、时分秒及 `weekday`，周日为 0。`yagp.time()` 继续用于单调计时。 |
| `yagp.media()` | `media_changed` | `status`、`available` 和 `playing`。约每秒 2 次检查系统媒体会话，状态有 `playing`、`paused`、`stopped`、`none` 和 `unavailable`。不注册系统媒体会话的播放器可能不会被发现。 |
| `yagp.audio_peak()` | `audio_peak` | 默认多媒体输出端点的峰值，约每秒最多 30 次，范围 0 到 1。没有读数时返回 `nil`。静音或低峰值不能用来判断播放状态。 |

在事件处理函数中调用相应查询即可。桌面数据按需采集，多个角色共享快照。媒体在后台读取，首次查询可能暂时没有结果。没有相关订阅时引擎不会为这些数据持续轮询。

每个窗口有 `id`、`pid`、`foreground`、`minimized`。窗口关闭后系统可能复用句柄，请在窗口消失时清除关联。非最小化窗口提供 `outer`、可用时的 `client`，以及 `visible_edges.top/bottom/left/right`。外框优先使用 DWM 扩展框架边界，内框是转到屏幕坐标的客户区。自绘标题栏可能属于客户区。矩形格式为 `{x,y,w,h}`，允许多屏负坐标。水平边的 `[first,last)` 是绝对横坐标，竖边则为纵坐标。遮挡按上方窗口的矩形相减估算，未逐像素还原透明区、圆角或阴影。

## 角色 ID 和状态存储

| 标识 | 作用范围 | 如何取得 |
|---|---|---|
| 运行时 ID | 当前引擎内的角色操作、事件与关联。销毁引擎后失效 | `yagp_load`、`YagpCharacter.id`、Lua `yagp.id` 三者相同 |
| 存储 ID | `read/write` 回调的第二个参数。脚本重载或替换角色素材时保留 | 默认每次加载自动分配。跨启动恢复时用 `yagp_set_storage_resolver` 指定 |

`yagp.load_state(key)` 读取字符串或 `nil`，`yagp.save_state(key, value)` 返回成功标记，值为 `nil` 表示删除。值最长 4096 字节。CLI 按原有配置 ID 保存，键为 1 到 64 个 ASCII 字母、数字、下划线或连字符。嵌入时通过 `YagpOptions.read/write` 提供存储，默认关闭。宿主通过 `yagp_set_state` 提供的实时状态独立于角色存档。

需要跨启动恢复时，宿主应在加载前决定存储 ID。下面的例子只加载一个角色，宿主将它的固定编号保存在 `options.user` 指向的结构中。

```c
typedef struct Host {
    uint64_t pet_id;
    /* The read and write callbacks use the same host context. */
} Host;

static uint64_t storage_id(void *user, const wchar_t *package, const wchar_t *image)
{
    (void)image;
    return package ? 0 : ((Host *)user)->pet_id;
}

static YagpResult load_pet(Yagp *engine, const wchar_t *image, const wchar_t *script)
{
    YagpResult r = yagp_set_storage_resolver(engine, storage_id);
    if (r != YAGP_OK) return r;
    return yagp_load_file(engine, image, script, NULL);
}
```

- 解析器在所属线程为每个新角色调用一次，早于 Lua 顶层的第一次读取。单角色的 `package` 为 `NULL`，角色包传入逻辑组名和各成员的素材名称。文件工具默认使用文件名，缺省组名为 `group`。字符串仅在回调期间有效。不同目录下的同名角色要结合宿主自己的存档槽位区分。
- 多角色宿主可以按存档槽位、包实例和成员查找稳定 ID。同一素材的多个实例应分配不同编号。非零 ID 与仍在使用的 ID 冲突时，加载返回 `YAGP_FAILED`。角色包导入失败会回滚本次创建的成员。
- 返回 0 禁用当前角色的存储。传入 `yagp_set_storage_resolver(engine, NULL)` 恢复自动分配，只影响之后的加载。升级使用预览版存档的宿主时，请在解析器里返回原存档键。
- 隐藏时换脚本会立即清理旧脚本的动画片段和临时设置，新脚本等显示时启动。脚本顶层调用 `hide()` 再 `show()` 只初始化一次。启动失败后可用 `yagp_reload` 显式重试。

## 角色创作

[示例脚本](../example/legacy-demo/desktop.lua) 用 `yagp.hitbox()` 把脚底贴在工作区下沿，每走 6 秒坐下休息 4 秒。休息时关闭 `update`，用 `yagp.after` 唤醒。有足够宽的窗沿时会跟随该窗口，失去支撑时回到地面。把 `use_windows` 改为 `false` 即可忽略窗口。托盘脚本菜单可重载、预览已注册动画、显示碰撞框。宿主对应使用 `yagp_reload`、`yagp_preview` 和 `yagp_list`。预览会切换当前播放片段，脚本仍可改变它。
