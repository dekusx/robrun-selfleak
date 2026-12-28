#ifndef FRIENDS_HPP
#define FRIENDS_HPP

#include <cstddef>

#define RR_FRIEND_NAME_MAX 40
#define RR_FRIENDS_MAX     128

struct rr_friend {
	long long id;
	char label[RR_FRIEND_NAME_MAX];
};

void rr_friends_init();
int rr_friends_count();
int rr_friends_get(int index, rr_friend* out);
int rr_friends_is(long long id);
int rr_friends_label(long long id, char* out, size_t capacity);
int rr_friends_add(long long id, const char* label);
int rr_friends_set_label(long long id, const char* label);
int rr_friends_remove(long long id);

#endif
