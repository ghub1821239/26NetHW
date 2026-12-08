SHELL := cmd.exe
.SHELLFLAGS := /c
CXX = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -Wpedantic -O2 -finput-charset=UTF-8 -fexec-charset=UTF-8 -static -pthread
LDLIBS = -lws2_32 -lshell32
HEADERS = transport.h protocol.h console.h

.PHONY: all show server client clean help
all: server.exe client.exe

server.exe: server.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) server.cpp -o $@ $(LDLIBS)

client.exe: client.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) client.cpp -o $@ $(LDLIBS)

show: all
	powershell -NoProfile -ExecutionPolicy Bypass -File demo.ps1

server: server.exe
	.\server.exe

client: client.exe
	.\client.exe

clean:
	powershell -NoProfile -Command "Remove-Item -LiteralPath 'server.exe','client.exe' -Force -ErrorAction SilentlyContinue; exit 0"

help:
	@echo make          Build server.exe and client.exe
	@echo make show     Open one server and three client windows (user1, user2, user3)
	@echo make server   Run server in this terminal
	@echo make client   Run client and enter a nickname
	@echo make clean    Remove only the two step2 executables
