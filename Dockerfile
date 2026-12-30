FROM ubuntu:24.04

# 编译依赖
RUN apt-get update && \
    apt-get install -y --no-install-recommends \
        build-essential \
        libsqlite3-dev \
        nginx && \
    rm -rf /var/lib/apt/lists/*

# 工作目录
WORKDIR /usr/src/myserver

# 复制源码
COPY include/ ./include/
COPY src/ ./src/

RUN g++ -std=c++17 -O0 -Iinclude -o myserver src/*.cpp -lsqlite3 -pthread

COPY UI/ ./UI/
COPY nginx.conf /etc/nginx/nginx.conf
COPY start.sh /start.sh
RUN chmod +x /start.sh

EXPOSE 80 8080 8081
CMD ["/start.sh"]
