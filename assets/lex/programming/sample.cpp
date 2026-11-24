// Bred4 visual sample for the C/C++ grammar.
#include <cstdint>
#include <string>
#include <vector>

namespace bred4 {

template <typename T>
class Ring {
public:
    explicit Ring(std::size_t cap) : data_(cap) {}

    void push(const T &value) {
        data_[head_] = value;
        head_ = (head_ + 1) % data_.size();
    }

    const T &operator[](std::size_t i) const { return data_[i]; }

private:
    std::vector<T> data_;
    std::size_t head_ = 0;
};

}  // namespace bred4

int main() {
    auto ring = bred4::Ring<int>(8);
    ring.push(42);
    const char *raw = R"(raw "string" with \n)";
    std::string text = "escaped \"quote\"";
    /* block comment */
    for (int i = 0; i < 3; ++i) ring.push(i);
    return ring[0] == 42 ? 0 : 1;
}
