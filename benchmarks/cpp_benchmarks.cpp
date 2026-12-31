// The library for C++: packing and unpacking in every mode, on one thread, and reading a part of a file.
#include "benchmark_data.hpp"

#include <benchmark/benchmark.h>

#include <array>

namespace {
	qoc::pack_options options_of(const benchmark::State& state) {
		qoc::pack_options options;
		options.settings.mode	 = static_cast<qoc::pack_mode>(state.range(0));
		options.settings.threads = 1;
		return options;
	}

	void count(benchmark::State& state) {
		state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(qoc_benchmarks::pixels().size()));
		state.SetLabel(std::string(to_string(static_cast<qoc::pack_mode>(state.range(0)))));
	}

	void BM_pack_cpp(benchmark::State& state) {
			for (auto _ : state) { benchmark::DoNotOptimize(qoc::pack(qoc_benchmarks::pixels(), options_of(state))); }
		count(state);
	}

	BENCHMARK(BM_pack_cpp)->DenseRange(0, 3)->Unit(benchmark::kMillisecond);

	void BM_unpack_cpp(benchmark::State& state) {
		const auto packed = qoc::pack(qoc_benchmarks::pixels(), options_of(state));
			for (auto _ : state) { benchmark::DoNotOptimize(qoc::decode(*packed, 1)); }
		count(state);
	}

	BENCHMARK(BM_unpack_cpp)->DenseRange(0, 3)->Unit(benchmark::kMillisecond);

	void BM_read_100_bytes(benchmark::State& state) {
		qoc::pack_options options;
		options.settings.chunk = 64u << 10u;
		const auto packed	   = qoc::pack(qoc_benchmarks::pixels(), options);
		const auto archive	   = qoc::archive::open(*packed);
		std::array<qoc::byte_t, 100> part {};
			for (auto _ : state) { benchmark::DoNotOptimize(archive->read(archive->entries().front(), 1'000'000, part, 1)); }
	}

	BENCHMARK(BM_read_100_bytes)->Unit(benchmark::kMicrosecond);
} // namespace
