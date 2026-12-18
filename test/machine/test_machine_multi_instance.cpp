#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include "machine/athrill_machine.h"

static void require(bool ok, const char *message)
{
	if (!ok) {
		std::fprintf(stderr, "FAIL: %s\n", message);
		std::exit(2);
	}
}

static std::string read_stream(FILE *stream)
{
	std::rewind(stream);
	std::string result;
	std::array<char, 4096> buffer;
	size_t size;
	while ((size = std::fread(buffer.data(), 1, buffer.size(), stream)) != 0) {
		result.append(buffer.data(), size);
	}
	return result;
}

static std::string read_file(const char *path)
{
	FILE *stream = std::fopen(path, "rb");
	require(stream != nullptr, path);
	auto result = read_stream(stream);
	std::fclose(stream);
	return result;
}

struct Fixture {
	std::unique_ptr<CmdOptionType> options = std::make_unique<CmdOptionType>();
	std::string elf;
	std::string expected_console;
	std::string expected_state;

	Fixture(char **args, uint64 timeout)
		: elf(read_file(args[2])), expected_console(read_file(args[3])), expected_state(read_file(args[4]))
	{
		options->core_id_num = 1;
		options->timeout = timeout;
		options->memfilepath = args[0];
		options->devcfgpath = args[1];
		options->load_filepath = args[2];
		options->load_file.data = reinterpret_cast<uint8 *>(elf.data());
		options->load_file.size = static_cast<uint32>(elf.size());
	}
};

struct Execution {
	std::unique_ptr<FILE, decltype(&std::fclose)> console{std::tmpfile(), std::fclose};
	std::unique_ptr<FILE, decltype(&std::fclose)> state{std::tmpfile(), std::fclose};
	AthrillMachine::Handle machine;

	Execution(Fixture &fixture, uint32 index)
	{
		require(console && state, "temporary streams");
		MachineError error;
		machine = AthrillMachine::create(*fixture.options, error);
		require(machine != nullptr && error.code == MachineError::Code::none, "create");
		require(machine->index() == index, "creation index");
		machine->set_output(console.get(), state.get());
		require(machine->start_background().code == MachineError::Code::none, "initialize");
	}

	void check(const Fixture &fixture)
	{
		require(read_stream(console.get()) == fixture.expected_console, "console bytes");
		auto actual = read_stream(state.get());
		if (actual != fixture.expected_state) {
			std::fprintf(stderr, "expected:\n%sactual:\n%s", fixture.expected_state.c_str(), actual.c_str());
			require(false, "state, FINAL and SAMPLES");
		}
	}
};

int main(int argc, char **argv)
{
	if (argc != 14) {
		std::fprintf(stderr, "usage: %s memory config elf console state memory config elf console state clock1 clock2 rounds\n", argv[0]);
		return 2;
	}
	Fixture a(argv + 1, std::strtoull(argv[11], nullptr, 10));
	Fixture b(argv + 6, std::strtoull(argv[12], nullptr, 10));
	unsigned rounds = std::strtoul(argv[13], nullptr, 10);
	for (unsigned i = 0; i < rounds; i++) {
		Execution first(a, 2 * i);
		Execution second(b, 2 * i + 1);
		std::atomic<unsigned> ready{0};
		std::atomic<bool> second_finished{false};
		auto execute = [&](Execution &execution) {
			ready.fetch_add(1);
			while (ready.load() != 2) {
				std::this_thread::yield();
			}
			require(execution.machine->run() == 0, "run");
		};
		std::thread one([&] { execute(first); });
		std::thread two([&] {
			execute(second);
			second_finished.store(true);
		});
		one.join();
		first.check(a);
		if (a.options->timeout < b.options->timeout) {
			require(!second_finished.load(), "survivor still running before destruction");
		}
		first.machine.reset();
		if (a.options->timeout < b.options->timeout) {
			require(!second_finished.load(), "survivor still running after destruction");
		}
		two.join();
		second.check(b);
	}
	MachineError error;
	require(!AthrillMachine::create_process(*a.options, error)
		&& error.code == MachineError::Code::not_supported, "process claim after multiple machines");
	a.options->is_interaction = TRUE;
	require(!AthrillMachine::create(*a.options, error)
		&& error.code == MachineError::Code::not_supported, "debugger refusal");
	a.options->is_interaction = FALSE;
	char asset[] = "asset";
	a.options->hakoniwa_asset_name = asset;
	require(!AthrillMachine::create(*a.options, error)
		&& error.code == MachineError::Code::not_supported, "Hakoniwa refusal");
	a.options->hakoniwa_asset_name = nullptr;
	a.options->fifocfgpath = asset;
	require(!AthrillMachine::create(*a.options, error)
		&& error.code == MachineError::Code::not_supported, "FIFO refusal");
	std::printf("PASS: %u concurrent pairs\n", rounds);
}
