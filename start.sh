#!/bin/bash

nginx -g 'daemon off;' &

cd /usr/src/myserver

./myserver 8081 &

exec ./myserver 8080
