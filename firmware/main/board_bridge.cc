/**
 * @file board_bridge.cc
 * @brief C++ 到 C 的桥接层，用于初始化 ZectrixBoard
 */

#include "zectrix_board.h"
#include "esp_err.h"

static ZectrixBoard* g_board = nullptr;

extern "C" {

esp_err_t zectrix_board_init(void) {
    if (g_board != nullptr) {
        return ESP_OK;  // 已经初始化
    }
    
    g_board = new ZectrixBoard();
    if (g_board == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    
    return g_board->Init();
}

void zectrix_board_deinit(void) {
    if (g_board != nullptr) {
        delete g_board;
        g_board = nullptr;
    }
}

}  // extern "C"
