#include <array>
#include <cstdio>
#include <cstring>
#include <thread>

#include "console_endpoint.h"
#include "../test_check.h"

int main()
{
	constexpr size_t capacity = 64 * 1024;
	ConsoleInputQueue input;
	FILE *diagnostics = std::tmpfile();
	TEST_CHECK(diagnostics != nullptr);
	ConsoleEndpoint endpoint(input, true, diagnostics);
	std::array<unsigned char, capacity> received{};

	// Disconnected output retains the newest bytes, in their original order.
	for (size_t i = 0; i < capacity + 123; i++) {
		endpoint.write(static_cast<unsigned char>(i), nullptr);
	}
	TEST_CHECK(endpoint.attach() == ConsoleEndpoint::AttachResult::ok);
	TEST_CHECK(endpoint.attach() == ConsoleEndpoint::AttachResult::busy);
	TEST_CHECK(endpoint.copy_output(received.data(), received.size()) == capacity);
	for (size_t i = 0; i < capacity; i++) {
		TEST_CHECK(received[i] == static_cast<unsigned char>(i + 123));
	}
	endpoint.consume_output(capacity);
	TEST_CHECK(!endpoint.has_output());

	// The server may leave the queue full while the CPU continues writing.
	for (size_t i = 0; i < capacity + 77; i++) {
		endpoint.write(static_cast<unsigned char>(i), nullptr);
	}
	TEST_CHECK(endpoint.copy_output(received.data(), received.size()) == capacity);
	for (size_t i = 0; i < capacity; i++) {
		TEST_CHECK(received[i] == static_cast<unsigned char>(i));
	}
	endpoint.detach();
	std::rewind(diagnostics);
	char message[100];
	TEST_CHECK(std::fgets(message, sizeof(message), diagnostics) != nullptr);
	TEST_CHECK(std::strcmp(message, "Console: dropped 77 output bytes\n") == 0);
	TEST_CHECK(std::fgets(message, sizeof(message), diagnostics) == nullptr);
	TEST_CHECK(!endpoint.has_output());

	const uint8 byte = 'x';
	TEST_CHECK(endpoint.attach() == ConsoleEndpoint::AttachResult::ok);
	const uint32 available = endpoint.input_capacity();
	TEST_CHECK(endpoint.keyboard_input(&byte, 1) == 1);
	TEST_CHECK(endpoint.input_capacity() == available);
	endpoint.client_input(&byte, 1);
	TEST_CHECK(endpoint.input_capacity() == available - 1);
	endpoint.detach();
	TEST_CHECK(endpoint.keyboard_input(&byte, 1) == 1);
	TEST_CHECK(endpoint.input_capacity() == available - 2);
	std::array<uint8, 4096> keyboard{};
	TEST_CHECK(endpoint.keyboard_input(keyboard.data(), keyboard.size()) == available - 2);
	TEST_CHECK(endpoint.input_capacity() == 0);
	TEST_CHECK(endpoint.keyboard_input(&byte, 1) == 0);
	TEST_CHECK(endpoint.attach() == ConsoleEndpoint::AttachResult::ok);
	TEST_CHECK(endpoint.keyboard_input(&byte, 1) == 1);
	endpoint.detach();

	// Exercise output and attach/detach concurrently, without requiring sockets.
	std::thread producer([&endpoint] {
		for (size_t i = 0; i < capacity * 4; i++) {
			endpoint.write(static_cast<unsigned char>(i), nullptr);
		}
		endpoint.stop();
	});
	for (int i = 0; i < 100; i++) {
		const auto result = endpoint.attach();
		if (result == ConsoleEndpoint::AttachResult::stopped) {
			break;
		}
		TEST_CHECK(result == ConsoleEndpoint::AttachResult::ok);
		const auto size = endpoint.copy_output(received.data(), received.size());
		endpoint.consume_output(size);
		endpoint.detach();
	}
	producer.join();
	TEST_CHECK(endpoint.stopped());
	TEST_CHECK(endpoint.attach() == ConsoleEndpoint::AttachResult::stopped);
	std::fclose(diagnostics);
	return 0;
}
