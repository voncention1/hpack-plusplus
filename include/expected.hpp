#ifndef EXPECTED_DEFINED
#define EXPECTED_DEFINED

#include <exception>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace hpack {

    template<typename E>
    class Unexpected {
        E err_;
    public:
        constexpr explicit Unexpected(E err) noexcept(std::is_nothrow_move_constructible_v<E>)
            : err_(std::move(err)) {}

        constexpr const E& error() const& noexcept { return err_; }
        constexpr E& error() & noexcept { return err_; }
        constexpr E&& error() && noexcept { return std::move(err_); }
    };

    template<typename E>
    Unexpected(E) -> Unexpected<E>;

    template<typename T, typename E>
    class Expected;

    namespace detail {
        template<class> inline constexpr bool is_expected = false;
        template<class T, class E> inline constexpr bool is_expected<Expected<T, E>> = true;
        template<class> inline constexpr bool is_unexpected = false;
        template<class E> inline constexpr bool is_unexpected<Unexpected<E>> = true;
    }

    template<typename T, typename E>
    class [[nodiscard]] Expected {
        static_assert(std::is_object_v<T> && !std::is_array_v<T> && !std::is_const_v<T>);
        static_assert(std::is_object_v<E> && !std::is_array_v<E> && !std::is_const_v<E>);
        static_assert(std::is_nothrow_move_constructible_v<T>);
        static_assert(std::is_nothrow_move_constructible_v<E>);

        union {
            T val_;
            E err_;
        };
        bool ok_;

        // Wrong access terminates, in release builds too (as before)
        static constexpr void require(bool cond) noexcept {
            if (!cond) std::terminate();
        }

        constexpr void destroy() noexcept {
            if (ok_) std::destroy_at(std::addressof(val_));
            else     std::destroy_at(std::addressof(err_));
        }

        template<class Other>
        constexpr void construct_from(Other&& o) {
            if (o.ok_) std::construct_at(std::addressof(val_), std::forward<Other>(o).val_);
            else       std::construct_at(std::addressof(err_), std::forward<Other>(o).err_);
            ok_ = o.ok_;
        }

        template<class Self, class F>
        static constexpr auto and_then_impl(Self&& s, F&& f) {
            using R = std::remove_cvref_t<
                std::invoke_result_t<F, decltype(*std::forward<Self>(s))>>;
            static_assert(detail::is_expected<R>, "and_then: f must return Expected");
            static_assert(std::is_same_v<typename R::error_type, E>);

            if (s.ok_)
                return R(std::invoke(std::forward<F>(f), *std::forward<Self>(s)));
            return R(Unexpected<E>{std::forward<Self>(s).error()});
        }

        template<class Self, class F>
        static constexpr auto or_else_impl(Self&& s, F&& f) {
            using R = std::remove_cvref_t<
                std::invoke_result_t<F, decltype(std::forward<Self>(s).error())>>;
            static_assert(detail::is_expected<R>, "or_else: f must return Expected");
            static_assert(std::is_same_v<typename R::value_type, T>);

            if (s.ok_)
                return R(*std::forward<Self>(s));
            return R(std::invoke(std::forward<F>(f), std::forward<Self>(s).error()));
        }

        template<class Self, class F>
        static constexpr auto transform_impl(Self&& s, F&& f) {
            using U = std::remove_cvref_t<
                std::invoke_result_t<F, decltype(*std::forward<Self>(s))>>;
            using R = Expected<U, E>;

            if (s.ok_)
                return R(std::invoke(std::forward<F>(f), *std::forward<Self>(s)));
            return R(Unexpected<E>{std::forward<Self>(s).error()});
        }

        template<class Self, class F>
        static constexpr auto transform_error_impl(Self&& s, F&& f) {
            using G = std::remove_cvref_t<
                std::invoke_result_t<F, decltype(std::forward<Self>(s).error())>>;
            using R = Expected<T, G>;

            if (s.ok_)
                return R(*std::forward<Self>(s));
            return R(Unexpected<G>{
                std::invoke(std::forward<F>(f), std::forward<Self>(s).error())});
        }

    public:
        using value_type = T;
        using error_type = E;

        constexpr Expected() noexcept(std::is_nothrow_default_constructible_v<T>)
            requires std::is_default_constructible_v<T>
            : val_(), ok_(true) {}

        template<class U = T>
            requires (!std::is_same_v<std::remove_cvref_t<U>, Expected> &&
                      !detail::is_unexpected<std::remove_cvref_t<U>> &&
                      std::is_constructible_v<T, U>)
        constexpr explicit(!std::is_convertible_v<U, T>)
        Expected(U&& v) : val_(std::forward<U>(v)), ok_(true) {}

        template<class G>
            requires std::is_constructible_v<E, G>
        constexpr Expected(Unexpected<G> u)
            : err_(std::move(u).error()), ok_(false) {}

        constexpr Expected(const Expected& o)
            requires (std::is_copy_constructible_v<T> && std::is_copy_constructible_v<E>)
        {
            construct_from(o);
        }

        constexpr Expected(Expected&& o) noexcept { construct_from(std::move(o)); }

        // Copies happen while building `o`, so *this is never left empty
        constexpr Expected& operator=(Expected o) noexcept {
            destroy();
            construct_from(std::move(o));
            return *this;
        }

        constexpr ~Expected() { destroy(); }

        [[nodiscard]] constexpr bool has_value() const noexcept { return ok_; }
        [[nodiscard]] constexpr explicit operator bool() const noexcept { return ok_; }

        [[nodiscard]] constexpr T& value() & noexcept { require(ok_); return val_; }
        [[nodiscard]] constexpr const T& value() const& noexcept { require(ok_); return val_; }
        [[nodiscard]] constexpr T&& value() && noexcept { require(ok_); return std::move(val_); }

        [[nodiscard]] constexpr E& error() & noexcept { require(!ok_); return err_; }
        [[nodiscard]] constexpr const E& error() const& noexcept { require(!ok_); return err_; }
        [[nodiscard]] constexpr E&& error() && noexcept { require(!ok_); return std::move(err_); }

        [[nodiscard]] constexpr T* value_ptr() noexcept {
            return ok_ ? std::addressof(val_) : nullptr;
        }
        [[nodiscard]] constexpr const T* value_ptr() const noexcept {
            return ok_ ? std::addressof(val_) : nullptr;
        }
        [[nodiscard]] constexpr E* error_ptr() noexcept {
            return ok_ ? nullptr : std::addressof(err_);
        }
        [[nodiscard]] constexpr const E* error_ptr() const noexcept {
            return ok_ ? nullptr : std::addressof(err_);
        }

        [[nodiscard]] constexpr T& operator*() & noexcept { return value(); }
        [[nodiscard]] constexpr const T& operator*() const& noexcept { return value(); }
        [[nodiscard]] constexpr T&& operator*() && noexcept { return std::move(*this).value(); }
        [[nodiscard]] constexpr T* operator->() noexcept { return std::addressof(value()); }
        [[nodiscard]] constexpr const T* operator->() const noexcept { return std::addressof(value()); }

        template<class U>
        constexpr T value_or(U&& alt) const& {
            return ok_ ? val_ : static_cast<T>(std::forward<U>(alt));
        }
        template<class U>
        constexpr T value_or(U&& alt) && {
            return ok_ ? std::move(val_) : static_cast<T>(std::forward<U>(alt));
        }

        template<class F> constexpr auto and_then(F&& f) & { return and_then_impl(*this, std::forward<F>(f)); }
        template<class F> constexpr auto and_then(F&& f) const& { return and_then_impl(*this, std::forward<F>(f)); }
        template<class F> constexpr auto and_then(F&& f) && { return and_then_impl(std::move(*this), std::forward<F>(f)); }

        template<class F> constexpr auto or_else(F&& f) & { return or_else_impl(*this, std::forward<F>(f)); }
        template<class F> constexpr auto or_else(F&& f) const& { return or_else_impl(*this, std::forward<F>(f)); }
        template<class F> constexpr auto or_else(F&& f) && { return or_else_impl(std::move(*this), std::forward<F>(f)); }

        template<class F> constexpr auto transform(F&& f) & { return transform_impl(*this, std::forward<F>(f)); }
        template<class F> constexpr auto transform(F&& f) const& { return transform_impl(*this, std::forward<F>(f)); }
        template<class F> constexpr auto transform(F&& f) && { return transform_impl(std::move(*this), std::forward<F>(f)); }

        template<class F> constexpr auto transform_error(F&& f) & { return transform_error_impl(*this, std::forward<F>(f)); }
        template<class F> constexpr auto transform_error(F&& f) const& { return transform_error_impl(*this, std::forward<F>(f)); }
        template<class F> constexpr auto transform_error(F&& f) && { return transform_error_impl(std::move(*this), std::forward<F>(f)); }
    };

} // namespace hpack

#endif /* EXPECTED_DEFINED */