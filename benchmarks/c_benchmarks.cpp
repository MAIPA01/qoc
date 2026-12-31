// The library for C does the same work as the one for C++: these show how much its checks and copying cost.
#include "benchmark_data.hpp"

#include <qoc/qoc.h>

#include <benchmark/benchmark.h>

namespace {
	void BM_pack_c(benchmark::State& state) {
		qoc_options_t options {};
		options.mode	= static_cast<qoc_mode_t>(state.range(0));
		options.threads = 1;
			for (auto _ : state) {
				void* packed	 = nullptr;
				std::size_t size = 0;
				benchmark::DoNotOptimize(qoc_pack_memory(qoc_benchmarks::pixels().data(), qoc_benchmarks::pixels().size(),
				  &options, &packed, &size));
				qoc_free(packed);
			}
		state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(qoc_benchmarks::pixels().size()));
	}

	BENCHMARK(BM_pack_c)->DenseRange(0, 3)->Unit(benchmark::kMillisecond);

	void BM_unpack_c(benchmark::State& state) {
		const auto packed = qoc::pack(qoc_benchmarks::pixels());
			for (auto _ : state) {
				void* data		 = nullptr;
				std::size_t size = 0;
				benchmark::DoNotOptimize(qoc_unpack_memory(packed->data(), packed->size(), nullptr, 1, &data, &size));
				qoc_free(data);
			}
		state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(qoc_benchmarks::pixels().size()));
	}

	BENCHMARK(BM_unpack_c)->Unit(benchmark::kMillisecond);
} // namespace
