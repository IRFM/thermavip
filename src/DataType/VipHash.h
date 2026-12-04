/**
 * BSD 3-Clause License
 *
 * Copyright (c) 2025, Institute for Magnetic Fusion Research - CEA/IRFM/GP3 Victor Moncada, Leo Dubus, Erwan Grelier
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this
 *    list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its
 *    contributors may be used to endorse or promote products derived from
 *    this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
 * CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#ifndef VIP_HASH_H
#define VIP_HASH_H

#include <type_traits>
#include <utility>

#include <QtEndian>
#include <qhash.h>

#include "VipMath.h"
#include "VipRgb.h"
#include "VipComplex.h"

/**
 Strip down version of KOMIHASH hash function.
 See https://github.com/avaneev/komihash/tree/main for more details.
 */
VIP_DATA_TYPE_EXPORT size_t vipHashBytesKomihash(const void* Msg0, size_t MsgLen) noexcept;
/**
Murmur64 hash algorithm
*/
VIP_DATA_TYPE_EXPORT size_t vipHashBytesMurmur64(const void* Msg0, size_t MsgLen) noexcept;

/**
Compute the hash value of input bytes.
Uses vipHashBytesKomihash if possible (having fast 128 bits multiplication),
vipHashBytesMurmur64 otherwise.
*/
inline size_t vipHashBytes(const void* Msg0, size_t MsgLen) noexcept
{
#ifdef VIP_HAS_FAST_UMUL128
	return vipHashBytesKomihash(Msg0, MsgLen);
#else
	return vipHashBytesMurmur64(Msg0, MsgLen);
#endif
}

/**
Combine hash values
*/
inline void vipHashCombine(size_t& seed, size_t h2) noexcept
{
#ifdef Q_PROCESSOR_X86_64
	static constexpr std::uint64_t m = 14313749767032793493ULL;
	static constexpr std::uint64_t r = 47ULL;

	h2 *= m;
	h2 ^= h2 >> r;
	h2 *= m;

	seed ^= h2;
	seed *= m;
#else
	seed ^= h2 + 0x9e3779b9 + (seed << 6) + (seed >> 2);
#endif
}

namespace detail
{
	template<class T, class = void>
	struct SupportQHash : std::false_type
	{
	};
	template<class T>
	struct SupportQHash<T, std::void_t<decltype(qHash(std::declval<T&>(), 0))>> : std::true_type
	{
	};
}

/**
Compute the hash of given value.

If input valuye is arithmetic, complex or VipRGB, a 128 bits multiplication is used (if possible).
For other types, qHash is used if available. If not, std::hash is used instead.
*/
template<class T>
inline size_t vipHashValue(const T& value)
{
	if constexpr (std::is_arithmetic_v<T> || std::is_pointer_v<T>) {

		std::uint64_t val;
		if constexpr (std::is_pointer_v<T>)
			val = (std::uint64_t)(std::uintptr_t)value;
		if constexpr (sizeof(T) == 1)
			val = (std::uint64_t)value;
		else if constexpr (sizeof(T) == 2)
			val = (std::uint64_t)value;
		else {
			if constexpr (std::is_integral_v<T>)
				val = (std::uint64_t)value;
			else if constexpr (sizeof(T) > sizeof(std::uint64_t))
				// A type wider than the accumulator, long double on every platform
				// but this one: the copy below wrote past a variable on the stack.
				// Same treatment as a colour of an unexpected width, below.
				return vipHashBytes(&value, sizeof(value));
			else {
				val = 0;
				memcpy(&val, &value, sizeof(T));
			}
		}
#ifdef VIP_HAS_FAST_UMUL128
		static constexpr std::uint64_t k = 0xde5fb9d2630458e9ULL;
		std::uint64_t l, h;
		vipUmul128((std::uint64_t)val, k, &l, &h);
		return static_cast<size_t>(h + l);
#else
		std::uint64_t a = val;
		a ^= a >> 23;
		a *= 0x2127599bf4325c37ULL;
		a ^= a >> 47;
		return static_cast<size_t>(a);
#endif
	}
	else if constexpr (VipIsRgb_v<T>) {
		if constexpr (sizeof(T) == 4)
			return vipHashValue(reinterpret_cast<const quint32&>(value));
		else
			return vipHashBytes(&value, sizeof(value));
	}
	else if constexpr (VipIsComplex_v<T>) {
		size_t h = vipHashValue(value.real());
		vipHashCombine(h, vipHashValue(value.imag()));
		return h;
	}
	else if constexpr (detail::SupportQHash<T>::value) {
		return qHash(value, 0);
	}
	else
		return std::hash<T>{}(value);
}

#endif