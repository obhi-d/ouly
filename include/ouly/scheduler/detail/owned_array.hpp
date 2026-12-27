// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <utility>

namespace ouly::detail
{

/**
 * @brief Owner of a fixed number of value-initialized elements.
 *
 * The scheduler headers reach nearly every translation unit of a consumer, and there this costs a fraction of
 * instantiating std::unique_ptr<T[]>. T may be incomplete where the owning class defines its constructors, assignment
 * and destructor out of line.
 */
template <typename T>
class owned_array
{
public:
  owned_array() noexcept = default;
  explicit owned_array(std::size_t count) : data_(new T[count]()) {}
  owned_array(owned_array const&)                    = delete;
  auto operator=(owned_array const&) -> owned_array& = delete;
  owned_array(owned_array&& other) noexcept : data_(std::exchange(other.data_, nullptr)) {}
  auto operator=(owned_array&& other) noexcept -> owned_array&
  {
    if (this != &other)
    {
      // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
      delete[] std::exchange(data_, std::exchange(other.data_, nullptr));
    }
    return *this;
  }
  ~owned_array() noexcept
  {
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
    delete[] data_;
  }

  [[nodiscard]] auto get() const noexcept -> T*
  {
    return data_;
  }

  [[nodiscard]] auto operator[](std::size_t index) const noexcept -> T&
  {
    return data_[index];
  }

  explicit operator bool() const noexcept
  {
    return data_ != nullptr;
  }

private:
  T* data_ = nullptr;
};

} // namespace ouly::detail
