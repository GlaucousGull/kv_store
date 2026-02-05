
#include "kvs_container_adapter.h"

// 红黑树遍历专属接口
#if ENABLE_RBTREE
void kvs_rbtree_foreach(rb_node_t* node, kvs_container_foreach_cb cb, void* arg) {
    if(node == NULL) return;
    cb(node->key, node->value, arg);
    if(node->left) {
        kvs_rbtree_foreach(node->left, cb, arg);
    }
    if(node->right) {
        kvs_rbtree_foreach(node->right, cb, arg);
    }
}
#endif

// 统一容器遍历接口实现
int kvs_container_foreach(kvs_container_t* inst, kvs_container_foreach_cb cb, void* arg) {
    #if ENABLE_ARRAY
        kvs_array_t* array_handle = (kvs_array_t*)inst;
        if(array_handle == NULL || array_handle->table == NULL || cb == NULL) return -1;
        for(int i = 0; i < KVS_ARRAY_SIZE; i++) {
            if(array_handle->table[i].key && array_handle->table[i].value) {
                cb(array_handle->table[i].key, array_handle->table[i].value, arg);
            }
        }
        return 0;
    #elif ENABLE_RBTREE
        kvs_rbtree_t* rbtree_handle = (kvs_rbtree_t*)inst;
        if(rbtree_handle == NULL || cb == NULL) return -1;
        kvs_rbtree_foreach(rbtree_handle->node, cb, arg);
    #elif ENABLE_HASH
        kvs_htable_t* hasn_handle = (kvs_htable_t*)inst;
        if(hasn_handle == NULL || cb == NULL) return -1;
        for(int i = 0; i < hasn_handle->bucket_count; i++) {
            ht_node_t* node = hasn_handle[i].buckets;
            while(node) {
                cb(node->key, node->value, arg);
                node = node->next;
            }
        }
        return 0;
    #elif ENABLE_SKIPLIST
        kvs_skiplist_t *sl = (kvs_skiplist_t*)inst;
        if (!sl || !sl->header || !cb) return -1;
        
        // 从最底层遍历所有节点
        skip_node_t *node = sl->header->forward[0];
        while (node) {
            cb(node->key, node->value, arg);
            node = node->forward[0];
        }
        return 0;
    #endif
    return -1;
}