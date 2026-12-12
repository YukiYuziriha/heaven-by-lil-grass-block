#include <mutex>
using pthread_mutex_t=std::mutex;
#define pthread_mutex_init(a,b)
#define pthread_mutex_destroy(a)
#define pthread_mutex_lock(a) (a)->lock()
#define pthread_mutex_unlock(a) (a)->unlock()
