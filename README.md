# myserver

## 端口映射

| 位置 | 端口 | 说明 |
|---|---|---|
| 容器内 | `80` | Nginx 入口 |
| 容器内 | `8080` | myserver |
| 宿主机 | `7080` | 经 Nginx，浏览器和 curl 用 |
| 宿主机 | `7081` | 直连应用，压测对比用 |

---

## 1. Docker 启动

```bash
docker build -t myserver:1.0 .
docker volume create myserver-data
docker run -d --name myserver -p 7080:80 -p 7081:8080 \
  -v myserver-data:/usr/src/myserver/data myserver:1.0
```

改代码后重新构建并启动：

```bash
docker build -t myserver:1.0 .
docker rm -f myserver
docker run -d --name myserver -p 7080:80 -p 7081:8080 \
  -v myserver-data:/usr/src/myserver/data myserver:1.0
```

只检查能否编译：

```bash
docker run --rm -v "$PWD:/app" -w /app myserver:1.0 \
  g++ -std=c++17 -O0 -Wall -Wextra -Iinclude -o myserver src/*.cpp -lsqlite3 -pthread
```

---

## 2. 本机 CMake 构建

```bash
sudo apt update && sudo apt install -y libsqlite3-dev
cmake -S . -B build
cmake --build build
./build/myserver 8080
```

Nginx 反向代理和容器网络只能进 Docker 做。

---

## 3. 测试命令

```bash
# 本机 CMake，端口 8080
curl -i http://127.0.0.1:8080/
curl -s http://127.0.0.1:8080/cpu
curl -i -X POST -d "username=a&password=b" http://127.0.0.1:8080/register
curl -i -X POST -d "username=a&password=b" http://127.0.0.1:8080/login

# Docker，直连应用
curl -i http://localhost:7081/

# Docker，经 Nginx
curl -i http://localhost:7080/
```

登录、注册页面：<http://localhost:7080/login>、<http://localhost:7080/register>。

---

## 4. 路由与压测

| 路由 | 说明 |
|---|---|
| `GET /` | `Hello, World!` |
| `GET /io` | 每请求读 `UI/login.html` 1000 次，IO 密集 |
| `GET /cpu` | 递归 `fib(32)`，CPU 密集 |
| `GET /login`、`GET /register` | 登录页和注册页 |
| `POST /login`、`POST /register` | 表单提交，经过 SQLite |

压测统一用不优化的二进制：Dockerfile 产物或 `build/myserver`。

---

## 5. 清理

```bash
docker stop myserver && docker rm myserver
docker rmi myserver:1.0
docker builder prune
```
