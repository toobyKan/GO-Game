CC := g++
CFLAGS := -std=c++17 -Wall
INCLUDE_DIR := headers
SRC_DIR := src
BUILD_DIR := build

rwildcard = $(foreach d,$(wildcard $(1)*/),$(call rwildcard,$(d),$(2))) $(wildcard $(1)$(2))
APP_SRCS := main.cpp $(call rwildcard,$(SRC_DIR)/,*.cpp)
APP_OBJS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(APP_SRCS))

TARGET := $(BUILD_DIR)/main
SERVER_TARGET := $(BUILD_DIR)/go_server
TEST_TARGET := $(BUILD_DIR)/test_game_logic
GEOMETRY_TEST_TARGET := $(BUILD_DIR)/test_board_geometry
STATE_TEST_TARGET := $(BUILD_DIR)/test_state_manager
SDL_EVENT_SOURCE_TEST_TARGET := $(BUILD_DIR)/test_sdl_event_source
SESSION_TEST_TARGET := $(BUILD_DIR)/test_local_game_session
EDGE_GEOMETRY_TEST_TARGET := $(BUILD_DIR)/test_geometry_edge_cases
CODEC_TEST_TARGET := $(BUILD_DIR)/test_network_codec
FRAME_READER_TEST_TARGET := $(BUILD_DIR)/test_frame_reader
TCP_LISTENER_TEST_TARGET := $(BUILD_DIR)/test_tcp_listener
TCP_CLIENT_TEST_TARGET := $(BUILD_DIR)/test_tcp_network_client
ONLINE_SESSION_TEST_TARGET := $(BUILD_DIR)/test_online_game_session
SERVER_MATCH_TEST_TARGET := $(BUILD_DIR)/test_server_match
GAME_SERVER_TEST_TARGET := $(BUILD_DIR)/test_game_server
ONLINE_E2E_TEST_TARGET := $(BUILD_DIR)/test_online_end_to_end
LIBS := -lSDL2 -lSDL2_ttf

all: $(TARGET) $(SERVER_TARGET)

$(TARGET): $(APP_OBJS)
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ $(LIBS)

# -MMD writes build/<file>.d listing every header the .cpp included, and the
# -include below feeds those lists back to make. Without it, changing a
# header (for example a class's members) does not rebuild the .cpp files
# that use it, and stale objects disagree about the class's size and layout.
# -MP adds empty rules for the headers so deleting one does not break make.
$(BUILD_DIR)/%.o: %.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@ -I$(INCLUDE_DIR)

-include $(APP_OBJS:.o=.d)

$(TEST_TARGET): tests/test_game_logic.cpp src/board.cpp src/game_logic.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(GEOMETRY_TEST_TARGET): tests/test_board_geometry.cpp src/board_geometry.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(STATE_TEST_TARGET): tests/test_state_manager.cpp src/states/state_manager.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(SDL_EVENT_SOURCE_TEST_TARGET): tests/test_sdl_event_source.cpp src/sdl_event_source.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR) -lSDL2

$(SESSION_TEST_TARGET): tests/test_local_game_session.cpp src/local_game_session.cpp src/board.cpp src/game_logic.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(EDGE_GEOMETRY_TEST_TARGET): tests/test_geometry_edge_cases.cpp src/board_geometry.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(CODEC_TEST_TARGET): tests/test_network_codec.cpp src/network/network_codec.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(FRAME_READER_TEST_TARGET): tests/test_frame_reader.cpp src/network/frame_reader.cpp src/network/network_codec.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(TCP_LISTENER_TEST_TARGET): tests/test_tcp_listener.cpp src/network/tcp_listener.cpp src/network/tcp_stream.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(TCP_CLIENT_TEST_TARGET): tests/test_tcp_network_client.cpp src/network/tcp_network_client.cpp src/network/tcp_stream.cpp src/network/tcp_listener.cpp src/network/frame_reader.cpp src/network/network_codec.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(ONLINE_SESSION_TEST_TARGET): tests/test_online_game_session.cpp src/online_game_session.cpp src/network/network_codec.cpp tests/network_client/fake_network_client.cpp src/board.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(SERVER_MATCH_TEST_TARGET): tests/test_server_match.cpp src/server/server_match.cpp src/online_game_session.cpp src/network/network_codec.cpp tests/network_client/fake_network_client.cpp src/board.cpp src/game_logic.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(GAME_SERVER_TEST_TARGET): tests/test_game_server.cpp src/server/game_server.cpp src/server/server_match.cpp src/board.cpp src/game_logic.cpp src/network/network_codec.cpp src/network/frame_reader.cpp src/network/tcp_stream.cpp src/network/tcp_listener.cpp src/network/tcp_network_client.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(ONLINE_E2E_TEST_TARGET): tests/test_online_end_to_end.cpp src/online_game_session.cpp src/server/game_server.cpp src/server/server_match.cpp src/board.cpp src/game_logic.cpp src/network/network_codec.cpp src/network/frame_reader.cpp src/network/tcp_stream.cpp src/network/tcp_listener.cpp src/network/tcp_network_client.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

$(SERVER_TARGET): server_main.cpp src/server/game_server.cpp src/server/server_match.cpp src/board.cpp src/game_logic.cpp src/network/network_codec.cpp src/network/frame_reader.cpp src/network/tcp_stream.cpp src/network/tcp_listener.cpp
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $^ -o $@ -I$(INCLUDE_DIR)

server: $(SERVER_TARGET)

test: $(TEST_TARGET) $(GEOMETRY_TEST_TARGET) $(STATE_TEST_TARGET) $(SDL_EVENT_SOURCE_TEST_TARGET) $(SESSION_TEST_TARGET) $(EDGE_GEOMETRY_TEST_TARGET) $(CODEC_TEST_TARGET) $(FRAME_READER_TEST_TARGET) $(TCP_LISTENER_TEST_TARGET) $(TCP_CLIENT_TEST_TARGET) $(ONLINE_SESSION_TEST_TARGET) $(SERVER_MATCH_TEST_TARGET) $(GAME_SERVER_TEST_TARGET) $(ONLINE_E2E_TEST_TARGET)
	./$(TEST_TARGET)
	./$(GEOMETRY_TEST_TARGET)
	./$(STATE_TEST_TARGET)
	./$(SDL_EVENT_SOURCE_TEST_TARGET)
	./$(SESSION_TEST_TARGET)
	./$(EDGE_GEOMETRY_TEST_TARGET)
	./$(CODEC_TEST_TARGET)
	./$(FRAME_READER_TEST_TARGET)
	./$(TCP_LISTENER_TEST_TARGET)
	./$(TCP_CLIENT_TEST_TARGET)
	./$(ONLINE_SESSION_TEST_TARGET)
	./$(SERVER_MATCH_TEST_TARGET)
	./$(GAME_SERVER_TEST_TARGET)
	./$(ONLINE_E2E_TEST_TARGET)

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all test clean server
