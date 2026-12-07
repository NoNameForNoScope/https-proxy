CXX := g++
CXXFLAGS := -Wall -Wextra -std=c++17 -Iinclude -pthread
TARGET := proxy_server
TEST_TARGET := parse_test
SRCS := src/main.cpp src/core/HTTPRequest.cpp src/core/HTTPResponse.cpp src/config/Config.cpp src/log/Logger.cpp src/pool/ThreadPool.cpp src/forward/SocketIO.cpp src/server/Server.cpp src/server/ClientHandler.cpp src/intercept/InterceptQueue.cpp src/ui/TerminalEditor.cpp
HPPS := $(wildcard include/*/*.hpp)
TEST_SRCS := tests/parse_test.cpp src/core/HTTPRequest.cpp src/core/HTTPResponse.cpp

.PHONY: all clean test tsan

all: $(TARGET) 

$(TARGET): $(SRCS) $(HPPS)
	$(CXX) $(CXXFLAGS) $(SRCS) -o $@

$(TEST_TARGET): $(TEST_SRCS) $(HPPS)
	$(CXX) $(CXXFLAGS) $(TEST_SRCS) -o $@

test: $(TEST_TARGET)
	./$(TEST_TARGET)

tsan:
	$(CXX) $(CXXFLAGS) -g -fsanitize=thread $(SRCS) -o $(TARGET)_tsan

clean:
	rm -rf proxy_server $(TEST_TARGET) $(TARGET)_tsan
