#ifndef MEM_HPP
#define MEM_HPP

#include <cstddef>
#include <cstdint>

struct mem_rd_req {
	uint64_t addr;
	uint32_t size;
	void* dst;
};

struct mem_region {
	uint64_t base;
	uint64_t size;
	uint32_t state;
	uint32_t protect;
	uint32_t type;
};

struct mem_thread_ctx {
	uint64_t rip;
	uint64_t rsp;
	uint64_t rbp;
	uint64_t rflags;
	uint32_t tid;
	uint32_t ok;
};

extern uint32_t g_rr_pid;
extern volatile long g_mem_calls;
extern volatile long g_mem_bytes;
extern volatile long g_mem_ok;
extern long g_batch_status;
extern long g_batch_info;
extern long g_batch_expected;

int rr_drv_open();
void rr_drv_close();
int rr_drv_ready();
int rr_read(uint64_t addr, void* out, size_t n);
int rr_read_batch(mem_rd_req* items, int n);
int rr_write(uint64_t addr, const void* in, size_t n);
int rr_query_region(uint64_t addr, mem_region* out);
int rr_drv_alloc_remote(uint32_t pid, size_t size, uint32_t protect, uint64_t* out);
long rr_drv_get_context(uint32_t thread_id, mem_thread_ctx* out);
int rr_drv_mouse_synth(int dx, int dy, unsigned long* diag_out);

uint64_t rr_u64(uint64_t addr);
uint32_t rr_u32(uint64_t addr);
int32_t rr_i32(uint64_t addr);
float rr_f32(uint64_t addr);

int rr_attach(const char* exe_name);
void rr_force_pid(uint32_t pid);
int rr_process_visible(uint32_t pid);
uint64_t rr_image_base();
uint64_t rr_peb();
int rr_module(const char* name, uint64_t* base, uint32_t* size);
int rr_modules(char* names, uint64_t* bases, uint32_t* sizes, int max);
int rr_scan(uint64_t start, uint64_t size, const uint8_t* pat, const char* mask, uint64_t* hits, int max_hits);

#endif
