# bench/loadgen — 最小 HTTP 压测器

本机没有 `ab`/`wrk`，用一个 C++ 短连接压测器测 cppserver 的直连 QPS。

## 编译

```bash
cd /home/user/Project/cppserver/bench
g++ -O2 -std=c++17 -pthread loadgen.cpp -o loadgen
```

客户端用 `-O2`，避免压测器自己成为瓶颈；服务端 `build/myserver` 是 CMake 默认档位（`-O0`），两组不要混。

## 启动服务端

```bash
cd /home/user/Project/cppserver
./build/myserver 18082
```

## 运行

```bash
# GET，64 并发，10 秒
./loadgen 18082 / 64 10

# CPU 密集
./loadgen 18082 /cpu 32 10

# IO 密集
./loadgen 18082 /io 64 10

# SQLite 登录：先注册一个用户
curl -s -o /dev/null -X POST \
  -d 'username=qps_user_1&password=qps_pass_1' \
  http://127.0.0.1:18082/register
./loadgen 18082 /login 32 10 'username=qps_user_1&password=qps_pass_1'
```

参数：`<port> <path> <threads> <seconds> [POST_BODY]`。  
每个线程关闭循环：建连 → 发一个请求 → 读到 EOF → 关闭 → 下一个。与服务端「一请求一连接」模型一致。

## 2026-12-12 本机结果

环境：AMD Ryzen 7 8845H，8 核 16 线程，11 GB，WSL2；服务端 `-O0`；客户端 32/64 线程；每场景 10 秒，0 失败。

| 场景 | 并发 | QPS | P99 | 请求数 |
|---|---:|---:|---:|---:|
| `GET /` | 64 | 14,948 | 6.2 ms | 149,709 |
| `GET /cpu`（fib 32） | 32 | 733 | 60 ms | 7,365 |
| `GET /io`（1000 次读文件） | 64 | 837 | 94 ms | 8,440 |
| `POST /login`（SQLite） | 32 | 9,712 | 11 ms | 97,198 |

## 测试说明

- 客户端和服务端运行在同一台机器上，共享 CPU，这组数字仅适合同环境内横向对比。
- 压测器只统计是否收到响应字节，不校验 HTTP 状态码；0 失败表示没有连接/读写失败，不代表全部返回 200。
- 测的是直连应用端口，不经过 Nginx。
- 服务端为一请求一连接，未测试 keep-alive；改为长连接后需重新测量。
- 服务端 `-O0` 是刻意的：`-O2` 会展开递归，`/cpu` 的数字会失真。Dockerfile 也是 `-O0`。
