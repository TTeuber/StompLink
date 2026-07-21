# Host-side unit tests for the StompLink protocol. Usage: make test
CC ?= cc
CFLAGS ?= -std=c99 -Wall -Wextra -Werror -O1

BUILD := build

test: $(BUILD)/test_proto $(BUILD)/test_proto_cpp
	$(BUILD)/test_proto
	$(BUILD)/test_proto_cpp

# Same suite compiled as C++ to prove the header works for the Daisy build
$(BUILD)/test_proto_cpp: test_proto.c ../stomplink_proto.h | $(BUILD)
	$(CXX) -std=c++14 -Wall -Wextra -Werror -O1 -x c++ test_proto.c -o $@

$(BUILD)/test_proto: test_proto.c ../stomplink_proto.h | $(BUILD)
	$(CC) $(CFLAGS) test_proto.c -o $@

$(BUILD):
	mkdir -p $(BUILD)

clean:
	rm -rf $(BUILD)

.PHONY: test clean
