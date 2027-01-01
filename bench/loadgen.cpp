// Minimal closed-loop HTTP/1.1 load generator for local benchmarking.
// One connection per request, matching cppserver's Connection: close model.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

struct Stats {
  long long ok = 0;
  long long fail = 0;
  std::vector<double> lat_ms;
};

static bool RequestOnce(int port, const std::string& req, double& ms) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;

  struct timeval tv{};
  tv.tv_sec = 2;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));
  inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

  auto t0 = std::chrono::steady_clock::now();
  if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
    close(fd);
    return false;
  }

  size_t sent = 0;
  while (sent < req.size()) {
    ssize_t n = send(fd, req.data() + sent, req.size() - sent, MSG_NOSIGNAL);
    if (n <= 0) {
      close(fd);
      return false;
    }
    sent += static_cast<size_t>(n);
  }

  char buf[8192];
  bool got = false;
  while (true) {
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if (n > 0) {
      got = true;
      continue;
    }
    if (n == 0) break;
    if (errno == EINTR) continue;
    break;
  }
  close(fd);

  auto t1 = std::chrono::steady_clock::now();
  ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  return got;
}

int main(int argc, char** argv) {
  if (argc < 5) {
    std::cerr << "usage: loadgen <port> <path> <threads> <seconds> [POST_BODY]\n";
    return 1;
  }
  int port = std::stoi(argv[1]);
  std::string path = argv[2];
  int threads = std::stoi(argv[3]);
  int seconds = std::stoi(argv[4]);
  std::string body = argc > 5 ? argv[5] : "";

  std::string req;
  if (body.empty()) {
    req = "GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
  } else {
    req = "POST " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n" +
          "Content-Type: application/x-www-form-urlencoded\r\n" +
          "Content-Length: " + std::to_string(body.size()) + "\r\n" +
          "Connection: close\r\n\r\n" + body;
  }

  std::atomic<bool> stop{false};
  std::vector<Stats> all(threads);
  auto start = std::chrono::steady_clock::now();

  std::vector<std::thread> workers;
  workers.reserve(threads);
  for (int t = 0; t < threads; ++t) {
    workers.emplace_back([&, t]() {
      Stats& s = all[t];
      s.lat_ms.reserve(20000);
      while (!stop.load(std::memory_order_relaxed)) {
        double ms = 0;
        if (RequestOnce(port, req, ms)) {
          ++s.ok;
          s.lat_ms.push_back(ms);
        } else {
          ++s.fail;
        }
      }
    });
  }

  std::this_thread::sleep_for(std::chrono::seconds(seconds));
  stop.store(true);
  for (auto& w : workers) w.join();
  auto end = std::chrono::steady_clock::now();

  long long ok = 0, fail = 0;
  std::vector<double> lat;
  for (auto& s : all) {
    ok += s.ok;
    fail += s.fail;
    lat.insert(lat.end(), s.lat_ms.begin(), s.lat_ms.end());
  }
  std::sort(lat.begin(), lat.end());

  double elapsed = std::chrono::duration<double>(end - start).count();
  auto pct = [&](double p) -> double {
    if (lat.empty()) return 0;
    size_t i = static_cast<size_t>(p * (lat.size() - 1));
    return lat[i];
  };
  double sum = 0;
  for (double v : lat) sum += v;

  std::cout << "path=" << path << " threads=" << threads
            << " seconds=" << elapsed << "\n";
  std::cout << "ok=" << ok << " fail=" << fail
            << " qps=" << (ok / elapsed) << "\n";
  std::cout << "latency_ms avg=" << (lat.empty() ? 0 : sum / lat.size())
            << " p50=" << pct(0.50) << " p99=" << pct(0.99)
            << " max=" << (lat.empty() ? 0 : lat.back()) << "\n";
  return 0;
}
