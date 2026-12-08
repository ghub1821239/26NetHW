CXX = g++
SHELL := cmd.exe
.SHELLFLAGS := /d /c
SDK ?= deps/npcap-sdk
CXXFLAGS = -std=c++11 -O2 -Wall -Wextra -pedantic -finput-charset=UTF-8 -fexec-charset=UTF-8
CPPFLAGS = -I"$(SDK)/Include"
LDLIBS = "$(SDK)/Lib/x64/wpcap.lib" -lws2_32
LDFLAGS = -static-libgcc -static-libstdc++
# 仅为运行进程添加 Npcap DLL 路径，不修改系统环境变量。
RUN = set "PATH=%SystemRoot%\System32\Npcap;%PATH%" && .\main.exe
ARGS ?=

.PHONY: all run list help
all: main.exe

main.exe: main.cpp ethernet.h
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) main.cpp $(LDFLAGS) $(LDLIBS) -o $@

run: main.exe
	@$(RUN) $(ARGS)

list: main.exe
	@$(RUN) --list

help: main.exe
	@$(RUN) --help
