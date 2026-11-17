#include <vector>
#include <string>
#include <map>

namespace sample {
// aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa

template <typename T>
class Box
{
public:
    explicit Box(const T& value) : value_(value) {}
    const T& get() const { return value_; }
    void set(const T& value) { value_ = value; }
private:
    T value_;
};

// sample function 0
int compute_0(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 1
int compute_1(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 2
int compute_2(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 3
int compute_3(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 4
int compute_4(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 5
int compute_5(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 6
int compute_6(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 7
int compute_7(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 8
int compute_8(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 9
int compute_9(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 10
int compute_10(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 11
int compute_11(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 12
int compute_12(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 13
int compute_13(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 14
int compute_14(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 15
int compute_15(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 16
int compute_16(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 17
int compute_17(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 18
int compute_18(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 19
int compute_19(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 20
int compute_20(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 21
int compute_21(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 22
int compute_22(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 23
int compute_23(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 24
int compute_24(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 25
int compute_25(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 26
int compute_26(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 27
int compute_27(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 28
int compute_28(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 29
int compute_29(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 30
int compute_30(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 31
int compute_31(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 32
int compute_32(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 33
int compute_33(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 34
int compute_34(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 35
int compute_35(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 36
int compute_36(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 37
int compute_37(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 38
int compute_38(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 39
int compute_39(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 40
int compute_40(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 41
int compute_41(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 42
int compute_42(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 43
int compute_43(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 44
int compute_44(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 45
int compute_45(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 46
int compute_46(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 47
int compute_47(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 48
int compute_48(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 49
int compute_49(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 50
int compute_50(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 51
int compute_51(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 52
int compute_52(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 53
int compute_53(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 54
int compute_54(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 55
int compute_55(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 56
int compute_56(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 57
int compute_57(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 58
int compute_58(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 59
int compute_59(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 60
int compute_60(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 61
int compute_61(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 62
int compute_62(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 63
int compute_63(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 64
int compute_64(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 65
int compute_65(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 66
int compute_66(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 67
int compute_67(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 68
int compute_68(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 69
int compute_69(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 70
int compute_70(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 71
int compute_71(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 72
int compute_72(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 73
int compute_73(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 74
int compute_74(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 75
int compute_75(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 76
int compute_76(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 77
int compute_77(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 78
int compute_78(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 79
int compute_79(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 80
int compute_80(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 81
int compute_81(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 82
int compute_82(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 83
int compute_83(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 84
int compute_84(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 85
int compute_85(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 86
int compute_86(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 87
int compute_87(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 88
int compute_88(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 89
int compute_89(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 90
int compute_90(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 91
int compute_91(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 92
int compute_92(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 93
int compute_93(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 94
int compute_94(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 95
int compute_95(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 96
int compute_96(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 97
int compute_97(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 98
int compute_98(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 99
int compute_99(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 100
int compute_100(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 101
int compute_101(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 102
int compute_102(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 103
int compute_103(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 104
int compute_104(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 105
int compute_105(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 106
int compute_106(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 107
int compute_107(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 108
int compute_108(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 109
int compute_109(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 110
int compute_110(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 111
int compute_111(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 112
int compute_112(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 113
int compute_113(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 114
int compute_114(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 115
int compute_115(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 116
int compute_116(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 117
int compute_117(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 118
int compute_118(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 119
int compute_119(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 120
int compute_120(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 121
int compute_121(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 122
int compute_122(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 123
int compute_123(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 124
int compute_124(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 125
int compute_125(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 126
int compute_126(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 127
int compute_127(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 128
int compute_128(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 129
int compute_129(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 130
int compute_130(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 131
int compute_131(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 132
int compute_132(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 133
int compute_133(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 134
int compute_134(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 135
int compute_135(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 136
int compute_136(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 137
int compute_137(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 138
int compute_138(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 139
int compute_139(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 140
int compute_140(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 141
int compute_141(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 142
int compute_142(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 143
int compute_143(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 144
int compute_144(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 145
int compute_145(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 146
int compute_146(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 147
int compute_147(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 148
int compute_148(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 149
int compute_149(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 150
int compute_150(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 151
int compute_151(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 152
int compute_152(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 153
int compute_153(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 154
int compute_154(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 155
int compute_155(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 156
int compute_156(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 157
int compute_157(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 158
int compute_158(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 159
int compute_159(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 160
int compute_160(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 161
int compute_161(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 162
int compute_162(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 163
int compute_163(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 164
int compute_164(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 165
int compute_165(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 166
int compute_166(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 167
int compute_167(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 168
int compute_168(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 169
int compute_169(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 170
int compute_170(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 171
int compute_171(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 172
int compute_172(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 173
int compute_173(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 174
int compute_174(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 175
int compute_175(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 176
int compute_176(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 177
int compute_177(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 178
int compute_178(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 179
int compute_179(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 180
int compute_180(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 181
int compute_181(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 182
int compute_182(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 183
int compute_183(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 184
int compute_184(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 185
int compute_185(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 186
int compute_186(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 187
int compute_187(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 188
int compute_188(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 189
int compute_189(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 190
int compute_190(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 191
int compute_191(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 192
int compute_192(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 193
int compute_193(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 194
int compute_194(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 195
int compute_195(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 196
int compute_196(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 197
int compute_197(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 198
int compute_198(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 199
int compute_199(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 200
int compute_200(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 201
int compute_201(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 202
int compute_202(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 203
int compute_203(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 204
int compute_204(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 205
int compute_205(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 206
int compute_206(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 207
int compute_207(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 208
int compute_208(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 209
int compute_209(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 210
int compute_210(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 6);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 211
int compute_211(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 7);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 212
int compute_212(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 8);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 213
int compute_213(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 9);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 214
int compute_214(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 10);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 215
int compute_215(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 11);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 216
int compute_216(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 12);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 217
int compute_217(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 13);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 218
int compute_218(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 14);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 219
int compute_219(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 15);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 220
int compute_220(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 16);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 221
int compute_221(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 0);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 222
int compute_222(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 1);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 223
int compute_223(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 2);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 224
int compute_224(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 3);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 225
int compute_225(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 4);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

// sample function 226
int compute_226(int a, int b)
{
    Box<int> box(a + b);
    std::vector<int> values;
    for (int k = 0; k < 8; ++k) {
        values.push_back(box.get() + k * 5);
    }
    int total = 0;
    for (int value : values) {
        total += value;
    }
    return total;
}

}
