#!/bin/bash

# 启动 Nginx（反向代理，监听 80），后台运行
nginx -g 'daemon off;' &

cd /usr/src/myserver

# 第二个后端实例（监听 8081），供 Nginx 轮询
./myserver 8081 &

# 主实例（监听 8080）；exec 让它成为 PID 1，容器随应用存活
exec ./myserver 8080
