/* This code is subject to the terms of the Mozilla Public License, v.2.0. http://mozilla.org/MPL/2.0/. */
#pragma once

#include "bit_extractor.h"
#include <array>
#include <cmath>
#include <utility>

namespace image_hash
{

template <unsigned CELLSIZE>
class ahash_result
{
public:
	static const int FAST = 5;
	static const int ALL = 9;
	static constexpr unsigned CELLAREA = (CELLSIZE+2)*(CELLSIZE+2);

	// 10 bits at a time, for CELLSIZE=8.
	// turns out using 10 uint16_ts is faster than 2 uint64_ts (uint128)
	using bit_rows = std::array<uint16_t, CELLSIZE+2>;

	// out from the center.
	// 4 == center.
	// 5, 7, 3, 1 == sides.
	// 8, 0, 2, 6 == corners.
	// mode=FAST will discard the corner checks.
	static constexpr std::array<unsigned, 9> _ORDER = {4, 5, 7, 3, 1, 8, 0, 2, 6};

public:
	class iterator
	{
	public:
		iterator(const ahash_result& hr, unsigned i=0)
			: _hr(hr)
			, _i(i)
		{}

		std::pair<unsigned, uint64_t> operator*()
		{
			unsigned idx = _hr._ORDER[_i];
			return {idx, _hr._results[idx]};
		}

		iterator& operator++()
		{
			++_i;
			return *this;
		}

		bool operator!=(const iterator& other) const
		{
			return _i != other._i;
		}

	protected:
		const ahash_result& _hr;
		unsigned _i;
	};

public:
	ahash_result(const bit_rows& bits, unsigned mode=ALL)
		: _mode(mode)
		, _results{}
	{
		if (mode == ALL)
		{
			for (unsigned pos = 0; pos < 9; ++pos)
				_results[pos] = extract_bits(bits, pos%3, pos/3);
		}
		else
		{
			for (unsigned pos : {1, 3, 4, 5, 7})
				_results[pos] = extract_bits(bits, pos%3, pos/3);
		}
	}

	static uint64_t extract_bits(const bit_rows& bits, unsigned x, unsigned y)
	{
		// x> = [0, 2]. y => [0, 2]
		constexpr uint64_t mask = (1 << CELLSIZE) - 1;
		uint64_t res = 0;
		for (unsigned r = 0; r < CELLSIZE; ++r)
			res = (res << CELLSIZE) | ((bits[y+r] >> (2-x)) & mask);
		return res;
	}

	iterator begin() const
	{
		return iterator(*this);
	}

	iterator end() const
	{
		return iterator(*this, _mode);
	}

	uint64_t operator[](unsigned idx) const
	{
		return _results[idx];
	}

	size_t size() const
	{
		return _results.size();
	}

protected:
	int _mode;
	std::array<uint64_t, 9> _results;
};

}
