#include "kv_strore.h"
#if ENABLE_RBTREE

/*************************************************************************
 * 红黑树实现的KV存储模块
 * 功能：提供基于红黑树的KV增删改查接口，替代原数组实现（O(n)→O(logn)）
 * 红黑树特性：
 * 1. 节点是红色或黑色
 * 2. 根节点是黑色
 * 3. 所有叶子节点（NIL）是黑色
 * 4. 红色节点的子节点都是黑色
 * 5. 从任一节点到其所有叶子的路径包含相同数目的黑色节点
 *************************************************************************/
#include <stdint.h>
#include <string.h>
#include <stdlib.h>  // malloc/free依赖
#include "kv_strore.h" 

/*************************************************************************
 * 全局变量定义
 *************************************************************************/
kvs_rbtree_t global_rbtree;

/*************************************************************************
 * 宏定义：红黑树节点颜色
 *************************************************************************/
#define RB_RED   0    // 红节点（新插入节点默认红色）
#define RB_BLACK 1    // 黑节点（根节点必须为黑色）

/*************************************************************************
 * 红黑树核心操作 - 基础工具函数
 *************************************************************************/

/**
 * @brief 初始化红黑树根节点
 * @param root 红黑树根节点指针
 * @return 无
 * @note 根节点初始化为空，表示空树
 */
static inline void rb_init_root(rb_root_t *root) {
    if (root == NULL) return;
    root->node = NULL;  // 空树根节点置NULL
}

/**
 * @brief 创建红黑树新节点（内部辅助函数）
 * @param key 节点key（字符串）
 * @param value 节点value（字符串）
 * @return 成功返回新节点指针，失败返回NULL（内存分配失败）
 * @note 1. 新节点默认红色 2. 自动截断过长的key/value，避免越界
 */
static inline rb_node_t* rb_create_node(const char *key, const char *value) {
    // 内存分配
    rb_node_t *node = (rb_node_t*)kvs_malloc(sizeof(rb_node_t));
    if (!node) {
        return NULL;  // 内存分配失败
    }

    // 初始化节点内存（清空脏数据）
    memset(node, 0, sizeof(rb_node_t));

    // 拷贝key/value（-1留空字符位置，避免越界）
    if (key != NULL) {
        strncpy(node->key, key, sizeof(node->key)-1);
    }
    if (value != NULL) {
        strncpy(node->value, value, sizeof(node->value)-1);
    }

    // 红黑树节点属性初始化
    node->color = RB_RED;        // 新节点默认红色（减少修复次数）
    node->parent = NULL;         // 父节点初始为空
    node->left = NULL;           // 左子节点初始为空
    node->right = NULL;          // 右子节点初始为空

    return node;
}

/*************************************************************************
 * 红黑树核心操作 - 旋转（维持树平衡的核心）
 *************************************************************************/

/**
 * @brief 红黑树左旋转（内部辅助函数）
 * @param node 旋转的基准节点
 * @param root 红黑树根节点指针
 * @return 无
 * @note 旋转逻辑：
 *       1. 将node的右孩子right作为新的父节点
 *       2. right的左子树变为node的右子树
 *       3. node变为right的左子树
 */
static void rb_rotate_left(rb_node_t *node, rb_root_t *root) {
    if (node == NULL || root == NULL) return;

    // 1. 保存node的右孩子
    rb_node_t *right = node->right;
    if (right == NULL) return;  // 右孩子为空，无需旋转

    // 2. 将right的左子树挂载到node的右子树
    node->right = right->left;
    if (right->left != NULL) {
        right->left->parent = node;  // 更新左子树的父节点为node
    }

    // 3. 更新right的父节点（继承node的父节点）
    right->parent = node->parent;
    if (node->parent == NULL) {
        root->node = right;  // node是根节点，旋转后right成为新根
    } else if (node == node->parent->left) {
        node->parent->left = right;  // node是左孩子，更新父节点的左孩子
    } else {
        node->parent->right = right; // node是右孩子，更新父节点的右孩子
    }

    // 4. 将node挂载为right的左孩子
    right->left = node;
    node->parent = right;
}

/**
 * @brief 红黑树右旋转（内部辅助函数）
 * @param node 旋转的基准节点
 * @param root 红黑树根节点指针
 * @return 无
 * @note 旋转逻辑与左旋转对称：
 *       1. 将node的左孩子left作为新的父节点
 *       2. left的右子树变为node的左子树
 *       3. node变为left的右子树
 */
static void rb_rotate_right(rb_node_t *node, rb_root_t *root) {
    if (node == NULL || root == NULL) return;

    // 1. 保存node的左孩子
    rb_node_t *left = node->left;
    if (left == NULL) return;  // 左孩子为空，无需旋转

    // 2. 将left的右子树挂载到node的左子树
    node->left = left->right;
    if (left->right != NULL) {
        left->right->parent = node;  // 更新右子树的父节点为node
    }

    // 3. 更新left的父节点（继承node的父节点）
    left->parent = node->parent;
    if (node->parent == NULL) {
        root->node = left;  // node是根节点，旋转后left成为新根
    } else if (node == node->parent->right) {
        node->parent->right = left;  // node是右孩子，更新父节点的右孩子
    } else {
        node->parent->left = left;   // node是左孩子，更新父节点的左孩子
    }

    // 4. 将node挂载为left的右孩子
    left->right = node;
    node->parent = left;
}

/*************************************************************************
 * 红黑树核心操作 - 插入（含平衡修复）
 *************************************************************************/

/**
 * @brief 红黑树插入后平衡修复（内部辅助函数）
 * @param node 刚插入的新节点
 * @param root 红黑树根节点指针
 * @return 无
 * @note 修复场景：
 * 1. 新节点是根节点 → 置为黑色
 * 2. 父节点是黑色 → 无需修复
 * 3. 父节点是红色（违反性质4）→ 分3种子场景修复
 */
static void rb_insert_fixup(rb_node_t *node, rb_root_t *root) {
    if (node == NULL || root == NULL) return;

    // 循环修复：直到父节点不是红色 或 节点成为根节点
    while (node->parent != NULL && node->parent->color == RB_RED) {
        // 场景1：父节点是祖父节点的左孩子
        if (node->parent == node->parent->parent->left) {
            // 获取叔叔节点（祖父节点的右孩子）
            rb_node_t *uncle = node->parent->parent->right;

            // 子场景1.1：叔叔节点是红色 → 重染色
            if (uncle != NULL && uncle->color == RB_RED) {
                node->parent->color = RB_BLACK;    // 父节点置黑
                uncle->color = RB_BLACK;           // 叔叔节点置黑
                node->parent->parent->color = RB_RED; // 祖父节点置红
                node = node->parent->parent;       // 向上继续检查
            }
            // 子场景1.2：叔叔节点是黑色 → 旋转+重染色
            else {
                // 子场景1.2.1：新节点是父节点的右孩子 → 先左旋父节点
                if (node == node->parent->right) {
                    node = node->parent;
                    rb_rotate_left(node, root);
                }
                // 子场景1.2.2：新节点是父节点的左孩子 → 右旋祖父节点+重染色
                node->parent->color = RB_BLACK;
                node->parent->parent->color = RB_RED;
                rb_rotate_right(node->parent->parent, root);
            }
        }
        // 场景2：父节点是祖父节点的右孩子（与场景1对称）
        else {
            // 获取叔叔节点（祖父节点的左孩子）
            rb_node_t *uncle = node->parent->parent->left;

            // 子场景2.1：叔叔节点是红色 → 重染色
            if (uncle != NULL && uncle->color == RB_RED) {
                node->parent->color = RB_BLACK;
                uncle->color = RB_BLACK;
                node->parent->parent->color = RB_RED;
                node = node->parent->parent;
            }
            // 子场景2.2：叔叔节点是黑色 → 旋转+重染色
            else {
                // 子场景2.2.1：新节点是父节点的左孩子 → 先右旋父节点
                if (node == node->parent->left) {
                    node = node->parent;
                    rb_rotate_right(node, root);
                }
                // 子场景2.2.2：新节点是父节点的右孩子 → 左旋祖父节点+重染色
                node->parent->color = RB_BLACK;
                node->parent->parent->color = RB_RED;
                rb_rotate_left(node->parent->parent, root);
            }
        }
    }

    // 根节点强制置黑（保证红黑树性质2）
    root->node->color = RB_BLACK;
}

/**
 * @brief 红黑树插入KV对（对外接口封装前的内部函数）
 * @param root 红黑树根节点指针
 * @param key 要插入的key（非空）
 * @param value 要插入的value（非空）
 * @return 0-插入成功，-1-key已存在/参数错误/内存分配失败
 * @note 插入流程：
 * 1. 检查参数合法性
 * 2. 查找插入位置（判断key是否已存在）
 * 3. 创建新节点并挂载
 * 4. 修复红黑树平衡
 */
static int rb_insert(rb_root_t *root, const char *key, const char *value) {
    // 1. 参数合法性检查
    if (root == NULL || key == NULL || value == NULL) {
        return -1;  // 空指针参数错误
    }

    // 2. 查找插入位置（二叉查找树规则）
    rb_node_t *parent = NULL;    // 父节点指针
    rb_node_t *curr = root->node;// 当前遍历节点
    while (curr != NULL) {
        parent = curr;
        // 比较key：决定插入左/右子树
        int cmp = strcmp(key, curr->key);
        if (cmp == 0) {
            return -1;  // key已存在，插入失败
        } else if (cmp < 0) {
            curr = curr->left;  // key更小，走左子树
        } else {
            curr = curr->right; // key更大，走右子树
        }
    }

    // 3. 创建新节点并挂载到父节点
    rb_node_t *new_node = rb_create_node(key, value);
    if (new_node == NULL) {
        return -1;  // 内存分配失败
    }
    new_node->parent = parent;
    if (parent == NULL) {
        root->node = new_node;  // 空树，新节点作为根
    } else if (strcmp(key, parent->key) < 0) {
        parent->left = new_node; // 挂载到父节点左孩子
    } else {
        parent->right = new_node;// 挂载到父节点右孩子
    }

    // 4. 修复红黑树平衡
    rb_insert_fixup(new_node, root);

    return 0;  // 插入成功
}

/*************************************************************************
 * 红黑树核心操作 - 查找
 *************************************************************************/

/**
 * @brief 红黑树根据key查找value（内部函数）
 * @param root 红黑树根节点指针
 * @param key 要查找的key（非空）
 * @return 成功返回value字符串指针，失败返回NULL（key不存在/参数错误）
 * @note 查找逻辑：二叉查找树规则，时间复杂度O(logn)
 */
static char* rb_search(rb_root_t *root, const char *key) {
    // 参数合法性检查
    if (root == NULL || key == NULL) {
        return NULL;
    }

    // 二叉查找树遍历
    rb_node_t *curr = root->node;
    while (curr != NULL) {
        int cmp = strcmp(key, curr->key);
        if (cmp == 0) {
            return curr->value;  // 找到key，返回对应的value
        } else if (cmp < 0) {
            curr = curr->left;   // key更小，走左子树
        } else {
            curr = curr->right;  // key更大，走右子树
        }
    }

    return NULL;  // key不存在
}

/*************************************************************************
 * 红黑树核心操作 - 修改
 *************************************************************************/

/**
 * @brief 红黑树修改指定key的value（内部函数）
 * @param root 红黑树根节点指针
 * @param key 要修改的key（非空）
 * @param new_value 新的value（非空）
 * @return 0-修改成功，-1-key不存在/参数错误
 * @note 仅修改value，不改变红黑树结构，无需平衡修复
 */
static int rb_modify(rb_root_t *root, const char *key, const char *new_value) {
    // 参数合法性检查
    if (root == NULL || key == NULL || new_value == NULL) {
        return -1;
    }

    // 查找要修改的节点
    rb_node_t *curr = root->node;
    while (curr != NULL) {
        int cmp = strcmp(key, curr->key);
        if (cmp == 0) {
            // 找到key，更新value（-1留空字符位置）
            strncpy(curr->value, new_value, sizeof(curr->value)-1);
            return 0;  // 修改成功
        } else if (cmp < 0) {
            curr = curr->left;
        } else {
            curr = curr->right;
        }
    }

    return -1;  // key不存在，修改失败
}

/*************************************************************************
 * 红黑树核心操作 - 删除（含平衡修复）
 *************************************************************************/

/**
 * @brief 查找以node为根的子树中最小节点（内部辅助函数）
 * @param node 子树根节点
 * @return 最小节点指针（最左子节点）
 * @note 红黑树删除时用于找后继节点
 */
static rb_node_t* rb_find_min(rb_node_t *node) {
    if (node == NULL) return NULL;
    // 最小节点是最左子节点
    while (node->left != NULL) {
        node = node->left;
    }
    return node;
}

/**
 * @brief 红黑树节点替换（内部辅助函数）
 * @param root 红黑树根节点指针
 * @param u 被替换的节点
 * @param v 用于替换的节点
 * @return 无
 * @note 用于删除节点时，将v节点挂载到u节点的位置
 */
static void rb_transplant(rb_root_t *root, rb_node_t *u, rb_node_t *v) {
    if (root == NULL || u == NULL) return;

    // 1. 更新父节点的子节点指针
    if (u->parent == NULL) {
        root->node = v;  // u是根节点，v成为新根
    } else if (u == u->parent->left) {
        u->parent->left = v;  // u是左孩子，替换左孩子
    } else {
        u->parent->right = v; // u是右孩子，替换右孩子
    }

    // 2. 更新v的父节点指针
    if (v != NULL) {
        v->parent = u->parent;
    }
}

/**
 * @brief 红黑树删除后平衡修复（内部辅助函数）
 * @param root 红黑树根节点指针
 * @param x 替换被删除节点的节点
 * @return 无
 * @note 修复场景：被删除节点是黑色时，可能违反红黑树性质5
 */
static void rb_delete_fixup(rb_root_t *root, rb_node_t *x) {
    if (root == NULL) return;

    // 循环修复：直到x是根节点 或 x是红色
    while (x != root->node && (x == NULL || x->color == RB_BLACK)) {
        // 场景1：x是父节点的左孩子
        if (x == x->parent->left) {
            // 获取兄弟节点（父节点的右孩子）
            rb_node_t *w = x->parent->right;

            // 子场景1.1：兄弟节点是红色 → 重染色+左旋
            if (w->color == RB_RED) {
                w->color = RB_BLACK;
                x->parent->color = RB_RED;
                rb_rotate_left(x->parent, root);
                w = x->parent->right;
            }

            // 子场景1.2：兄弟节点的两个子节点都是黑色 → 重染色
            if ((w->left == NULL || w->left->color == RB_BLACK) &&
                (w->right == NULL || w->right->color == RB_BLACK)) {
                w->color = RB_RED;
                x = x->parent;
            }
            // 子场景1.3：兄弟节点的子节点有红色 → 旋转+重染色
            else {
                // 子场景1.3.1：兄弟右孩子是黑色 → 右旋兄弟+重染色
                if (w->right == NULL || w->right->color == RB_BLACK) {
                    w->left->color = RB_BLACK;
                    w->color = RB_RED;
                    rb_rotate_right(w, root);
                    w = x->parent->right;
                }
                // 子场景1.3.2：兄弟右孩子是红色 → 左旋父节点+重染色
                w->color = x->parent->color;
                x->parent->color = RB_BLACK;
                if (w->right != NULL) {
                    w->right->color = RB_BLACK;
                }
                rb_rotate_left(x->parent, root);
                x = root->node;  // 修复完成，退出循环
            }
        }
        // 场景2：x是父节点的右孩子（与场景1对称）
        else {
            // 获取兄弟节点（父节点的左孩子）
            rb_node_t *w = x->parent->left;

            // 子场景2.1：兄弟节点是红色 → 重染色+右旋
            if (w->color == RB_RED) {
                w->color = RB_BLACK;
                x->parent->color = RB_RED;
                rb_rotate_right(x->parent, root);
                w = x->parent->left;
            }

            // 子场景2.2：兄弟节点的两个子节点都是黑色 → 重染色
            if ((w->right == NULL || w->right->color == RB_BLACK) &&
                (w->left == NULL || w->left->color == RB_BLACK)) {
                w->color = RB_RED;
                x = x->parent;
            }
            // 子场景2.3：兄弟节点的子节点有红色 → 旋转+重染色
            else {
                // 子场景2.3.1：兄弟左孩子是黑色 → 左旋兄弟+重染色
                if (w->left == NULL || w->left->color == RB_BLACK) {
                    w->right->color = RB_BLACK;
                    w->color = RB_RED;
                    rb_rotate_left(w, root);
                    w = x->parent->left;
                }
                // 子场景2.3.2：兄弟左孩子是红色 → 右旋父节点+重染色
                w->color = x->parent->color;
                x->parent->color = RB_BLACK;
                if (w->left != NULL) {
                    w->left->color = RB_BLACK;
                }
                rb_rotate_right(x->parent, root);
                x = root->node;  // 修复完成，退出循环
            }
        }
    }

    // 最后将x置为黑色（保证红黑树性质）
    if (x != NULL) {
        x->color = RB_BLACK;
    }
}

/**
 * @brief 红黑树删除指定key的节点（内部函数）
 * @param root 红黑树根节点指针
 * @param key 要删除的key（非空）
 * @return 0-删除成功，-1-key不存在/参数错误
 * @note 删除流程：
 * 1. 查找要删除的节点
 * 2. 处理删除节点的子节点（0/1/2个子节点）
 * 3. 释放节点内存
 * 4. 修复红黑树平衡
 */
static int rb_delete(rb_root_t *root, const char *key) {
    // 1. 参数合法性检查
    if (root == NULL || key == NULL) {
        return -2;
    }

    // 2. 查找要删除的节点z
    rb_node_t *z = root->node;
    while (z != NULL) {
        int cmp = strcmp(key, z->key);
        if (cmp == 0) {
            break;  // 找到要删除的节点
        } else if (cmp < 0) {
            z = z->left;
        } else {
            z = z->right;
        }
    }
    if (z == NULL) {
        return -1;  // key不存在，删除失败
    }

    // 3. 处理删除节点的子节点
    rb_node_t *y = z;            // 记录要删除/替换的节点
    rb_node_t *x = NULL;         // 替换y的节点
    uint8_t y_original_color = y->color; // 记录y的原始颜色

    // 子场景3.1：z没有左孩子 → 用右孩子替换z
    if (z->left == NULL) {
        x = z->right;
        rb_transplant(root, z, z->right);
    }
    // 子场景3.2：z没有右孩子 → 用左孩子替换z
    else if (z->right == NULL) {
        x = z->left;
        rb_transplant(root, z, z->left);
    }
    // 子场景3.3：z有两个孩子 → 用后继节点（右子树最小节点）替换z
    else {
        y = rb_find_min(z->right);        // 找z的后继节点
        y_original_color = y->color;      // 记录后继节点颜色
        x = y->right;                     // x是后继节点的右孩子

        // 子场景3.3.1：后继节点是z的直接右孩子
        if (y->parent == z) {
            if (x != NULL) {
                x->parent = y;  // 更新x的父节点
            }
        }
        // 子场景3.3.2：后继节点不是z的直接右孩子
        else {
            rb_transplant(root, y, y->right); // 替换后继节点
            y->right = z->right;              // 继承z的右子树
            y->right->parent = y;
        }

        // 用后继节点替换z
        rb_transplant(root, z, y);
        y->left = z->left;       // 继承z的左子树
        y->left->parent = y;
        y->color = z->color;     // 继承z的颜色
    }

    // 4. 释放被删除节点的内存
    kvs_free(z);

    // 5. 仅当被删除节点是黑色时，需要修复平衡
    if (y_original_color == RB_BLACK) {
        rb_delete_fixup(root, x);
    }

    return 0;  // 删除成功
}

/*************************************************************************
 * 红黑树核心操作 - 清空
 *************************************************************************/

/**
 * @brief 递归释放红黑树所有节点内存（内部辅助函数）
 * @param node 遍历的起始节点
 * @return 无
 * @note 后序遍历：先释放左/右子树，再释放当前节点，避免内存泄漏
 */
static void rb_free_nodes(rb_node_t *node) {
    if (node == NULL) return;

    // 1. 递归释放左子树
    rb_free_nodes(node->left);
    // 2. 递归释放右子树
    rb_free_nodes(node->right);
    // 3. 释放当前节点
    kvs_free(node);
}

/**
 * @brief 清空红黑树（对外接口）
 * @param root 红黑树根节点指针
 * @return 无
 * @note 1. 释放所有节点内存 2. 重置根节点为NULL 3. 避免内存泄漏
 */
void rb_clear(rb_root_t *root) {
    if (root == NULL) return;

    // 1. 释放所有节点内存
    rb_free_nodes(root->node);
    // 2. 重置根节点为空（空树）
    root->node = NULL;
}

/*************************************************************************
 * 对外暴露的KV操作接口（适配原数组接口，无感知替换）
 *************************************************************************/

/**
 * @brief 类型映射：将红黑树根节点映射为KV存储实例类型
 * @note 保证红黑树实现与原数组实现的接口一致性
 */
typedef rb_root_t kvs_rbtree_t;

/**
 * @brief 创建红黑树KV存储实例
 * @param inst KV存储实例指针
 * @return 0-创建成功，其他-失败
 * @note 初始化红黑树根节点，供上层调用
 */
int kvs_rbtree_create(kvs_rbtree_t *inst) {
    if (inst == NULL) {
        return -1;
    }
    rb_init_root(inst);  // 初始化根节点
    return 0;
}

/**
 * @brief 销毁红黑树KV存储实例
 * @param inst KV存储实例指针
 * @return 无
 * @note 清空所有节点并释放内存，避免内存泄漏
 */
void kvs_rbtree_destory(kvs_rbtree_t *inst) {
    if (inst == NULL) return;
    rb_clear(inst);  // 清空红黑树
}

/**
 * @brief 红黑树KV存储-设置（新增）KV对
 * @param inst KV存储实例指针
 * @param key 要设置的key
 * @param value 要设置的value
 * @return 0-成功，-1-key已存在/参数错误/内存分配失败
 * @note 上层调用的SET接口，封装rb_insert
 */
int kvs_rbtree_set(kvs_rbtree_t *inst, char *key, char *value) {
    if (inst == NULL || key == NULL || value == NULL) {
        return -1;
    }
    return rb_insert(inst, key, value);
}

/**
 * @brief 红黑树KV存储-根据key获取value
 * @param inst KV存储实例指针
 * @param key 要查找的key
 * @return 成功返回value指针，失败返回NULL
 * @note 上层调用的GET接口，封装rb_search
 */
char* kvs_rbtree_get(kvs_rbtree_t *inst, char *key) {
    // 参数合法性检查
    if (inst == NULL || key == NULL) {
        return NULL;
    }
    return rb_search(inst, key);
}

/**
 * @brief 红黑树KV存储-删除指定key的KV对
 * @param inst KV存储实例指针
 * @param key 要删除的key
 * @return 0-删除成功，-1-key不存在/参数错误
 * @note 上层调用的DEL接口，封装rb_delete
 */
int kvs_rbtree_del(kvs_rbtree_t *inst, char *key) {
    if (inst == NULL || key == NULL) {
        return -3;
    }
    return rb_delete(inst, key);
}

/**
 * @brief 红黑树KV存储-修改指定key的value
 * @param inst KV存储实例指针
 * @param key 要修改的key
 * @param value 新的value
 * @return 0-修改成功，-1-key不存在/参数错误
 * @note 上层调用的MOD接口，封装rb_modify
 */
int kvs_rbtree_mod(kvs_rbtree_t *inst, char *key, char *value) {
    if (inst == NULL || key == NULL || value == NULL) {
        return -1;
    }
    return rb_modify(inst, key, value);
}

/**
 * @brief 红黑树KV存储-检查key是否存在
 * @param inst KV存储实例指针
 * @param key 要检查的key
 * @return 0-key存在，-1-key不存在/参数错误
 * @note 上层调用的EXIST接口，基于rb_search实现
 */
int kvs_rbtree_exist(kvs_rbtree_t *inst, char *key) {
    // 参数合法性检查
    if (inst == NULL || key == NULL) {
        return -1;
    }
    // 存在返回0，不存在返回-1
    return (rb_search(inst, key) != NULL) ? 0 : -1;
}

#endif