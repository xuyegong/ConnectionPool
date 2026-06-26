# Book Management - 编译说明
#
# ┌────────────┐     ┌───────────────────────────┐
# │  server    │ ──► │  仅 Windows 编译运行       │
# │  (Windows) │     │  cl / MSVC 或 MinGW g++   │
# └────────────┘     └───────────────────────────┘
#
# ┌────────────┐     ┌───────────────────────────┐
# │  client    │ ──► │  仅 Ubuntu/Linux 编译运行  │
# │  (Linux)   │     │  make client / g++        │
# └────────────┘     └───────────────────────────┘

CXX      = g++
CXXFLAGS = -std=c++11 -Wall -O2

# ===== Server (Windows) =====
# 方式1: Visual Studio 开发者命令行
#   cl /EHsc /std:c++17 /I"." server.cpp task.cpp ConnectionPool.cpp ^
#      /link mysqlcppconn.lib ws2_32.lib
#
# 方式2: MinGW g++
#   g++ -std=c++17 -I"." -o server.exe server.cpp task.cpp ConnectionPool.cpp ^
#       -lmysqlcppconn -lws2_32

# ===== Client (Ubuntu/Linux) =====
client: client.cpp
	$(CXX) $(CXXFLAGS) -pthread -o client client.cpp

server: server.cpp task.cpp
	$(CXX) -std=c++17 -I"." -o server.exe server.cpp task.cpp ConnectionPool.cpp \
	    -lmysqlcppconn -lws2_32 -lpthread

clean:
	rm -f client server.exe
