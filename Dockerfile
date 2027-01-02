FROM ubuntu:24.04

# build dependencies
RUN apt-get update && \
    apt-get install -y --no-install-recommends \
        build-essential \
        libsqlite3-dev \
        nginx && \
    rm -rf /var/lib/apt/lists/*

# working directory
WORKDIR /usr/src/myserver

# copy source code
COPY include/ ./include/
COPY src/ ./src/

RUN g++ -std=c++17 -O0 -Iinclude -o myserver src/*.cpp -lsqlite3 -pthread

COPY UI/ ./UI/
COPY nginx.conf /etc/nginx/nginx.conf
COPY start.sh /start.sh
RUN chmod +x /start.sh

EXPOSE 80 8080 8081
CMD ["/start.sh"]
