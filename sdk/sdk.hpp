#ifndef SDK_HPP
#define SDK_HPP

#include <cstddef>
#include <cstdint>

#define U_OBJ_HEADER      0x10u
#define U_CLASS_NAME      0x10u
#define U_CLASS_NS        0x18u
#define U_CLASS_STATIC    0xB8u
#define U_CLASS_GENCONT   0xE8u
#define U_CLASS_INST_SIZE 0xF8u
#define U_STR_LEN         0x10u
#define U_STR_CHARS       0x14u
#define U_ARR_LEN         0x18u
#define U_ARR_DATA        0x20u
#define U_LIST_ITEMS      0x10u
#define U_LIST_SIZE       0x18u
#define U_DICT_BUCKETS    0x10u
#define U_DICT_ENTRIES    0x18u
#define U_DICT_COUNT      0x20u

#define PL(v) ((v) >= 0x10000ULL && (v) < 0x00007FFFFFFFFFFFULL)

#define RR_MAX_SYMBOLS 64
#define RR_MAX_STEPS   8

int u_valid(uint64_t p);
uint64_t u_klass(uint64_t obj);
int u_class_name(uint64_t klass, char* out, size_t n);
int u_is(uint64_t obj, const char* qualified);
uint64_t u_static_fields(uint64_t klass);
int u_string(uint64_t str, char* out, size_t n);
uint64_t u_chain(uint64_t base, const uint32_t* offsets, int count);
int u_list(uint64_t list, uint64_t* data);
int u_array(uint64_t arr, uint64_t* data);
int u_dict(uint64_t dict, int* count, uint64_t* entries, int* stride_hint);
int u_dict_value_offset(uint64_t dict, const char* want_class, int samples);
int u_find_float(uint64_t obj, uint32_t start, uint32_t end, float lo, float hi);

int chain_load(const char* path);
uint64_t chain_addr(const char* name);
int chain_defined(const char* name);
int chain_count();
const char* chain_name(int index);
uint64_t chain_value(int index);
int chain_sweep_ptr(uint64_t obj, uint32_t start, uint32_t end, const char* want_class, uint64_t* hits, int max);

#endif
