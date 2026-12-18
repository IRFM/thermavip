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

#ifndef VIP_NDARRAY_BUILDER_H
#define VIP_NDARRAY_BUILDER_H

#include "VipNDArray.h"
#include "VipLock.h"

#include <deque>
#include <mutex>
#include <limits>
#include <memory>

/// @brief Base class for VipNDArrayBuilder
class VipBaseNDArrayBuilder
{
public:
	VipBaseNDArrayBuilder() = default;
	virtual ~VipBaseNDArrayBuilder() = default;
	virtual void init(const VipNDArrayShape& shape, size_t max_buffers = std::numeric_limits<size_t>::max()) = 0;
	virtual bool isNull() const noexcept = 0;
	virtual auto dataType() const -> int = 0;
	virtual auto shape() const noexcept -> const VipNDArrayShape& = 0;
	virtual auto maxBuffers() const noexcept -> size_t = 0;

	virtual VipNDArray make() = 0;
};

/// @brief Helper class use to make VipNDArray of fixed type and shape.
///
/// VipNDArrayBuilder is mostly used by video devices to create the output image.
/// Using VipNDArrayBuilder instead of creating regular VipNDArray will ensure
/// that the video streaming will avoid most heavy allocations by reusing allocated
/// pixels accross video image. This is especially impactful for full HD videos.
template<class T>
class VipNDArrayBuilder : public VipBaseNDArrayBuilder
{
	struct Data
	{
		VipSpinlock lock;
		VipNDArrayShape shape;
		size_t max_buffers = 0;
		size_t array_size = 0;
		std::deque<std::unique_ptr<T[]>> ptr;
	};
	std::shared_ptr<Data> d_data;

public:
	VipNDArrayBuilder() = default;
	VipNDArrayBuilder(const VipNDArrayBuilder&) = default;
	VipNDArrayBuilder(VipNDArrayBuilder&&) noexcept = default;
	VipNDArrayBuilder& operator=(const VipNDArrayBuilder&) = default;
	VipNDArrayBuilder& operator=(VipNDArrayBuilder&&) noexcept = default;

	/// @brief Construct from a shape and a maximum number of buffers
	/// @param shape ND array shape returned ny make()
	/// @param max_buffers maximum number of stored ND array buffers
	VipNDArrayBuilder(const VipNDArrayShape& shape, size_t max_buffers = std::numeric_limits<size_t>::max()) { init(shape, max_buffers); }

	/// @brief (Re)Initialize from a shape and a maximum number of buffers
	/// @param shape ND array shape returned ny make()
	/// @param max_buffers maximum number of stored ND array buffers
	void init(const VipNDArrayShape& shape, size_t max_buffers = std::numeric_limits<size_t>::max())
	{
		d_data.reset(new Data());
		d_data->shape = shape;
		d_data->max_buffers = max_buffers;
		d_data->array_size = 1;
		for (qsizetype i = 0; i < shape.size(); ++i)
			d_data->array_size *= (size_t)shape[i];
	}

	bool isNull() const noexcept { return d_data.get() == nullptr; }
	auto shape() const noexcept -> const VipNDArrayShape&
	{
		static VipNDArrayShape inst;
		return d_data ? d_data->shape : inst;
	}
	auto dataType() const -> int { return qMetaTypeId<T>(); }
	auto maxBuffers() const noexcept -> size_t { return d_data ? d_data->max_buffers : (size_t)0; }

	/// @brief Returns a VipNDArray of given shape and type.
	/// Attempt to resuse the memory that was deallocated by
	/// another array created with this function.
	/// Returns an empty array if the VipNDArrayBuilder was not initialized.
	VipNDArray make()
	{
		if (!d_data)
			return {};

		T* ptr = nullptr;
		{
			std::scoped_lock<VipSpinlock> guard(d_data->lock);
			if (!d_data->ptr.empty()) {
				auto p = std::move(d_data->ptr.front());
				d_data->ptr.pop_front();
				ptr = p.release();
			}
		}
		if (!ptr) {

			auto size = d_data->array_size;
			(void)size;
			ptr = new T[d_data->array_size];
		}

		auto data = d_data;
		return VipNDArray(ptr, d_data->shape, [data](void* p) {
			std::scoped_lock<VipSpinlock> guard(data->lock);
			data->ptr.push_back(std::unique_ptr<T[]>(static_cast<T*>(p)));
		});
	}
};

#endif
