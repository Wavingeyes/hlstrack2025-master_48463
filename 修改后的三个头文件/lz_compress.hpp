/*
 * (c) Copyright 2019-2022 Xilinx, Inc. All rights reserved.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 */
#ifndef _XFCOMPRESSION_LZ_COMPRESS_HPP_
#define _XFCOMPRESSION_LZ_COMPRESS_HPP_

/**
 * @file lz_compress.hpp
 * @brief Header for modules used in LZ4 and snappy compression kernels.
 *
 * This file is part of Vitis Data Compression Library.
 */
#include "compress_utils.hpp"
#include "hls_stream.h"

#include <ap_int.h>
#include <assert.h>
#include <stdint.h>

namespace xf {
namespace compression {

/**
 * @brief Balanced LZ compress with optimized resource usage for xc7z020
 */
template <int MATCH_LEN,
          int MIN_MATCH,
          int LZ_MAX_OFFSET_LIMIT,
          int MATCH_LEVEL = 6,
          int MIN_OFFSET = 1,
          int LZ_DICT_SIZE = 1 << 12,
          int LEFT_BYTES = 64>
void lzCompress(hls::stream<ap_uint<8> >& inStream, hls::stream<ap_uint<32> >& outStream, uint32_t input_size) {
    const int c_dictEleWidth = (MATCH_LEN * 8 + 24);
    typedef ap_uint<MATCH_LEVEL * c_dictEleWidth> uintDictV_t;
    typedef ap_uint<c_dictEleWidth> uintDict_t;

    if (input_size == 0) return;
    
    // 单bank字典，使用统一的存储绑定
    uintDictV_t dict[LZ_DICT_SIZE];
    #pragma HLS BIND_STORAGE variable=dict type=ram_t2p impl=bram
    
    uintDictV_t resetValue = 0;
    for (int i = 0; i < MATCH_LEVEL; i++) {
        #pragma HLS UNROLL
        resetValue.range((i + 1) * c_dictEleWidth - 1, i * c_dictEleWidth + MATCH_LEN * 8) = -1;
    }

// 字典初始化
dict_flush:
    for (int i = 0; i < LZ_DICT_SIZE; i++) {
        #pragma HLS PIPELINE II=1
        #pragma HLS UNROLL FACTOR=4  // 适度展开减少初始化时间
        dict[i] = resetValue;
    }

    uint8_t present_window[MATCH_LEN];
    #pragma HLS ARRAY_PARTITION variable=present_window complete
    
    // 预加载数据
    for (uint8_t i = 1; i < MATCH_LEN; i++) {
        #pragma HLS PIPELINE II=1
        present_window[i] = inStream.read();
    }

    // 流水线寄存器 - 减少关键路径
    ap_uint<32> hash_value;
    uintDictV_t dict_read_value;
    uint8_t match_length;
    uint32_t match_offset;

lz_compress:
    for (uint32_t i = MATCH_LEN - 1; i < input_size - LEFT_BYTES; i++) {
        #pragma HLS PIPELINE II=1
        #pragma HLS dependence variable=dict inter false
        
        uint32_t currIdx = i - MATCH_LEN + 1;
        
        // 滑动窗口更新
        for (int m = 0; m < MATCH_LEN - 1; m++) {
            #pragma HLS UNROLL
            present_window[m] = present_window[m + 1];
        }
        present_window[MATCH_LEN - 1] = inStream.read();

        // 哈希计算
        if (MIN_MATCH == 3) {
            hash_value = (present_window[0] << 4) ^ (present_window[1] << 3) ^ 
                       (present_window[2] << 2) ^ (present_window[0] << 1) ^ present_window[1];
        } else {
            hash_value = (present_window[0] << 4) ^ (present_window[1] << 3) ^ 
                       (present_window[2] << 2) ^ present_window[3];
        }

        // 字典读取
        dict_read_value = dict[hash_value];

        // 匹配搜索 - 部分展开优化
        match_length = 0;
        match_offset = 0;
        
        for (int l = 0; l < MATCH_LEVEL; l++) {
            #pragma HLS UNROLL FACTOR=2  // 适度展开，平衡性能和资源
            uint8_t len = 0;
            bool done = 0;
            uintDict_t compareWith = dict_read_value.range((l + 1) * c_dictEleWidth - 1, l * c_dictEleWidth);
            uint32_t compareIdx = compareWith.range(c_dictEleWidth - 1, MATCH_LEN * 8);
            
            // 字节比较 - 完全展开以获得最佳性能
            for (int m = 0; m < MATCH_LEN; m++) {
                #pragma HLS UNROLL
                if (present_window[m] == compareWith.range((m + 1) * 8 - 1, m * 8) && !done) {
                    len++;
                } else {
                    done = 1;
                }
            }
            
            if ((len >= MIN_MATCH) && (currIdx > compareIdx) && 
                ((currIdx - compareIdx) < LZ_MAX_OFFSET_LIMIT) &&
                ((currIdx - compareIdx - 1) >= MIN_OFFSET)) {
                if ((len == 3) && ((currIdx - compareIdx - 1) > 4096)) {
                    len = 0;
                }
            } else {
                len = 0;
            }
            
            if (len > match_length) {
                match_length = len;
                match_offset = currIdx - compareIdx - 1;
            }
        }

        // 字典更新 - 移位寄存器方式
        uintDictV_t dictWriteValue = dict_read_value << c_dictEleWidth;
        for (int m = 0; m < MATCH_LEN; m++) {
            #pragma HLS UNROLL
            dictWriteValue.range((m + 1) * 8 - 1, m * 8) = present_window[m];
        }
        dictWriteValue.range(c_dictEleWidth - 1, MATCH_LEN * 8) = currIdx;
        dict[hash_value] = dictWriteValue;

        // 输出结果
        ap_uint<32> outValue = 0;
        outValue.range(7, 0) = present_window[0];
        outValue.range(15, 8) = match_length;
        outValue.range(31, 16) = match_offset;
        outStream << outValue;
    }

// 处理剩余数据
lz_compress_leftover:
    for (int m = 1; m < MATCH_LEN; m++) {
        #pragma HLS PIPELINE II=1
        ap_uint<32> outValue = 0;
        outValue.range(7, 0) = present_window[m];
        outStream << outValue;
    }

lz_left_bytes:
    for (int l = 0; l < LEFT_BYTES; l++) {
        #pragma HLS PIPELINE II=1
        ap_uint<32> outValue = 0;
        outValue.range(7, 0) = inStream.read();
        outStream << outValue;
    }
}

/**
 * @brief Stream version with optimized resource usage
 */
template <int MAX_INPUT_SIZE = 64 * 1024,
          class SIZE_DT = uint32_t,
          int MATCH_LEN,
          int MIN_MATCH,
          int LZ_MAX_OFFSET_LIMIT,
          int CORE_ID = 0,
          int MATCH_LEVEL = 6,
          int MIN_OFFSET = 1,
          int LZ_DICT_SIZE = 1 << 12,
          int LEFT_BYTES = 64>
void lzCompress(hls::stream<IntVectorStream_dt<8, 1> >& inStream, 
                hls::stream<IntVectorStream_dt<32, 1> >& outStream) {
    const uint16_t c_indxBitCnts = 24;
    const uint16_t c_fifo_depth = LEFT_BYTES + 2;
    const int c_dictEleWidth = (MATCH_LEN * 8 + c_indxBitCnts);
    typedef ap_uint<MATCH_LEVEL * c_dictEleWidth> uintDictV_t;
    typedef ap_uint<c_dictEleWidth> uintDict_t;
    const uint32_t totalDictSize = (1 << (c_indxBitCnts - 1));

#ifndef AVOID_STATIC_MODE
    static bool resetDictFlag = true;
    static uint32_t relativeNumBlocks = 0;
#else
    bool resetDictFlag = true;
    uint32_t relativeNumBlocks = 0;
#endif

    // 单bank字典，使用统一的存储绑定
    uintDictV_t dict[LZ_DICT_SIZE];
    #pragma HLS BIND_STORAGE variable=dict type=ram_t2p impl=bram

    uint8_t present_window[MATCH_LEN];
    #pragma HLS ARRAY_PARTITION variable=present_window complete
    
    hls::stream<uint8_t> lclBufStream("lclBufStream");
    #pragma HLS STREAM variable=lclBufStream depth=c_fifo_depth
    #pragma HLS BIND_STORAGE variable=lclBufStream type=fifo impl=srl

    IntVectorStream_dt<8, 1> inVal;
    IntVectorStream_dt<32, 1> outValue;

    while (true) {
        uint32_t iIdx = 0;
        
        if (resetDictFlag) {
            ap_uint<MATCH_LEVEL* c_dictEleWidth> resetValue = 0;
            for (int i = 0; i < MATCH_LEVEL; i++) {
                #pragma HLS UNROLL
                resetValue.range((i + 1) * c_dictEleWidth - 1, i * c_dictEleWidth + MATCH_LEN * 8) = -1;
            }
            
        dict_flush:
            for (int i = 0; i < LZ_DICT_SIZE; i++) {
                #pragma HLS PIPELINE II=1
                #pragma HLS UNROLL FACTOR=4
                dict[i] = resetValue;
            }
            resetDictFlag = false;
            relativeNumBlocks = 0;
        } else {
            relativeNumBlocks++;
        }

        auto nextVal = inStream.read();
        if (nextVal.strobe == 0) {
            outValue.strobe = 0;
            outStream << outValue;
            break;
        }

    // 填充窗口
    lz_fill_present_win:
        for (uint8_t i = 1; i < MATCH_LEN; i++) {
            #pragma HLS PIPELINE II=1
            inVal = nextVal;
            nextVal = inStream.read();
            present_window[i] = inVal.data[0];
        }

    // 填充缓冲区
    lz_fill_circular_buf:
        for (uint16_t i = 0; i < LEFT_BYTES; ++i) {
            #pragma HLS PIPELINE II=1
            inVal = nextVal;
            nextVal = inStream.read();
            lclBufStream << inVal.data[0];
        }

        outValue.strobe = 1;

    lz_compress:
        for (; nextVal.strobe != 0; ++iIdx) {
            #pragma HLS PIPELINE II=1
            
            uint32_t currIdx = (iIdx + (relativeNumBlocks * MAX_INPUT_SIZE)) - MATCH_LEN + 1;
            
            // 读取并更新缓冲区
            auto inValue = lclBufStream.read();
            lclBufStream << nextVal.data[0];
            nextVal = inStream.read();

            // 滑动窗口更新
            for (uint8_t m = 0; m < MATCH_LEN - 1; m++) {
                #pragma HLS UNROLL
                present_window[m] = present_window[m + 1];
            }
            present_window[MATCH_LEN - 1] = inValue;

            // 哈希计算
            uint32_t hash = 0;
            if (MIN_MATCH == 3) {
                hash = (present_window[0] << 4) ^ (present_window[1] << 3) ^ 
                       (present_window[2] << 2) ^ (present_window[0] << 1) ^ present_window[1];
            } else {
                hash = (present_window[0] << 4) ^ (present_window[1] << 3) ^ 
                       (present_window[2] << 2) ^ present_window[3];
            }

            // 字典操作
            uintDictV_t dictReadValue = dict[hash];
            
            // 匹配搜索
            uint8_t match_length = 0;
            uint32_t match_offset = 0;
            
            for (int l = 0; l < MATCH_LEVEL; l++) {
                #pragma HLS UNROLL FACTOR=2
                uint8_t len = 0;
                bool done = 0;
                uintDict_t compareWith = dictReadValue.range((l + 1) * c_dictEleWidth - 1, l * c_dictEleWidth);
                uint32_t compareIdx = compareWith.range(c_dictEleWidth - 1, MATCH_LEN * 8);
                
                for (uint8_t m = 0; m < MATCH_LEN; m++) {
                    #pragma HLS UNROLL
                    if (present_window[m] == compareWith.range((m + 1) * 8 - 1, m * 8) && !done) {
                        len++;
                    } else {
                        done = 1;
                    }
                }
                
                if ((len >= MIN_MATCH) && (currIdx > compareIdx) && 
                    ((currIdx - compareIdx) < LZ_MAX_OFFSET_LIMIT) &&
                    ((currIdx - compareIdx - 1) >= MIN_OFFSET) &&
                    (compareIdx >= (relativeNumBlocks * MAX_INPUT_SIZE))) {
                    if ((len == 3) && ((currIdx - compareIdx - 1) > 4096)) {
                        len = 0;
                    }
                } else {
                    len = 0;
                }
                
                if (len > match_length) {
                    match_length = len;
                    match_offset = currIdx - compareIdx - 1;
                }
            }

            // 字典更新
            uintDictV_t dictWriteValue = dictReadValue << c_dictEleWidth;
            for (int m = 0; m < MATCH_LEN; m++) {
                #pragma HLS UNROLL
                dictWriteValue.range((m + 1) * 8 - 1, m * 8) = present_window[m];
            }
            dictWriteValue.range(c_dictEleWidth - 1, MATCH_LEN * 8) = currIdx;
            dict[hash] = dictWriteValue;

            // 输出
            outValue.data[0].range(7, 0) = present_window[0];
            outValue.data[0].range(15, 8) = match_length;
            outValue.data[0].range(31, 16) = match_offset;
            outStream << outValue;
        }

        outValue.data[0] = 0;
        
    lz_compress_leftover:
        for (uint8_t m = 1; m < MATCH_LEN; ++m) {
            #pragma HLS PIPELINE II=1
            outValue.data[0].range(7, 0) = present_window[m];
            outStream << outValue;
        }

    lz_left_bytes:
        for (uint16_t l = 0; l < LEFT_BYTES; ++l) {
            #pragma HLS PIPELINE II=1
            outValue.data[0].range(7, 0) = lclBufStream.read();
            outStream << outValue;
        }

        resetDictFlag = ((relativeNumBlocks * MAX_INPUT_SIZE) >= (totalDictSize)) ? true : false;
        outValue.strobe = 0;
        outStream << outValue;
    }
}

} // namespace compression
} // namespace xf
#endif // _XFCOMPRESSION_LZ_COMPRESS_HPP_