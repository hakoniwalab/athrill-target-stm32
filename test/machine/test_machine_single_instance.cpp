#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>

#include "machine/athrill_machine.h"

static AthrillMachine::Handle create_single_machine(const CmdOptionType &options, MachineError &error)
{
#ifdef ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE
	return AthrillMachine::create_process(options, error);
#else
	return AthrillMachine::create(options, error);
#endif
}

static bool expect_rejected(const CmdOptionType &options, const char *attempt)
{
	MachineError error;
	auto machine = create_single_machine(options, error);
	if (machine != nullptr || error.code != MachineError::Code::not_supported || error.exit_status != 1) {
		std::fprintf(stderr, "%s: expected not_supported with exit status 1\n", attempt);
		return false;
	}
	return true;
}

static int test_race(const CmdOptionType &options, const CmdOptionType &missing_files)
{
	constexpr unsigned thread_count = 8;
	std::array<std::thread, thread_count> threads;
	std::array<AthrillMachine::Handle, thread_count> machines;
	std::array<MachineError, thread_count> errors;
	std::atomic<unsigned> waiting{thread_count};

	for (unsigned i = 0; i < thread_count; i++) {
		threads[i] = std::thread([&, i] {
			// Wait until every thread is ready to call create.
			waiting.fetch_sub(1);
			while (waiting.load() != 0) {
				std::this_thread::yield();
			}
			machines[i] = create_single_machine(options, errors[i]);
		});
	}
	for (auto &thread : threads) {
		thread.join();
	}

	unsigned successes = 0;
	for (unsigned i = 0; i < thread_count; i++) {
		if (machines[i] != nullptr) {
			if (errors[i].code != MachineError::Code::none || errors[i].exit_status != 0) {
				std::fprintf(stderr, "thread %u: expected success without an error\n", i);
				return 1;
			}
			successes++;
		}
		else if (errors[i].code != MachineError::Code::not_supported || errors[i].exit_status != 1) {
			std::fprintf(stderr, "thread %u: expected not_supported with exit status 1\n", i);
			return 1;
		}
	}
	if (successes != 1) {
		std::fprintf(stderr, "expected 1 successful create, got %u\n", successes);
		return 1;
	}

	if (!expect_rejected(missing_files, "while the machine exists")) {
		return 1;
	}
	for (auto &machine : machines) {
		machine.reset();
	}
	return expect_rejected(missing_files, "after destroying the machine") ? 0 : 1;
}

int main(int argc, char *argv[])
{
	if (argc != 5) {
		std::fprintf(stderr, "usage: %s race|missing-memory <memory> <device> <elf>\n", argv[0]);
		return 1;
	}
	const char *args[] = { argv[0], "-c1", "-m", argv[2], "-d", argv[3], argv[4] };
	const auto *options = parse_args(7, args);
	if (options == nullptr) {
		return 1;
	}

	char missing_memory[] = "missing-memory.txt";
	// Not on the stack: the options hold a 10 MB line buffer, more than the default stack on Linux.
	static CmdOptionType missing_files;
	missing_files = *options;
	missing_files.memfilepath = missing_memory;
	if (std::strcmp(argv[1], "missing-memory") == 0) {
		MachineError error;
		auto machine = create_single_machine(missing_files, error);
		if (machine != nullptr || error.code != MachineError::Code::configuration || error.exit_status != -1) {
			std::fprintf(stderr, "expected a memory configuration error with exit status -1\n");
			return 1;
		}
		return expect_rejected(*options, "after a failed create") ? 0 : 1;
	}

	char missing_device[] = "missing-device.txt";
	char missing_fifo[] = "missing-fifo.txt";
	char missing_elf[] = "missing.elf";
	missing_files.devcfgpath = missing_device;
	missing_files.fifocfgpath = missing_fifo;
	missing_files.load_filepath = missing_elf;
	return test_race(*options, missing_files);
}
