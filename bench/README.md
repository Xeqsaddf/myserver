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


