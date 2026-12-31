// Data for the benchmarks, the same in every run.
#pragma once
#ifndef _QOC_BENCHMARK_DATA_HPP_
#define _QOC_BENCHMARK_DATA_HPP_

#include <qoc/qoc.hpp>

#include <cstddef>
#include <random>

namespace qoc_benchmarks {
	// Rows of pixels with noise and repeated parts: 4 MB that pack to about a third.
	inline const qoc::buffer& pixels() {
		static const qoc::buffer data = [] {
			std::mt19937 random(1);
			qoc::buffer made;
			constexpr std::size_t size = 4 << 20, row = 3 * 640;
			made.reserve(size);
				for (std::size_t i = 0; i < size; ++i) {
						if (i > 50 * row && i / row % 10 < 3) { made.push_back(made[i - 50 * row]); }
						else { made.push_back(static_cast<qoc::byte_t>(i % row / 12 + i / row / 5 + i % 3 * 20 + random() % 4)); }
				}
			return made;
		}();
		return data;
	}
} // namespace qoc_benchmarks

#endif // _QOC_BENCHMARK_DATA_HPP_
