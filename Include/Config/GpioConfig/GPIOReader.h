/*********************************************************************
 * Created by user on 2023/7/31.
 * 作者 : 连思鑫
 * 文件名 : GPIOReader.h
 * 功能 : 用于读写GPIO的状态，支持读取和写入操作。
 *
 * 类 : GPIOReader
 * 方法 :
 *    - GPIOReader(const std::string &gpioPath)
 *      初始化GPIOReader对象，绑定指定的GPIO路径。
 *
 *    - bool readGPIOState()
 *      读取GPIO的当前状态，返回高/低电平。
 *
 *    - bool WriteGPIOState(bool state)
 *      写入GPIO的状态，设置为高/低电平。
 *
 *    - bool hanError() const
 *      检查是否存在初始化错误。
 *
 * 使用示例 :
 * ```cpp
 * #include "GPIOReader.h"
 *
 * int main() {
 *     LSX_LIB::Config::GPIOReader gpioReader("/sys/class/gpio/gpio27");
 *     bool gpioState = false;
 *     if (gpioReader.tryReadGPIOState(gpioState)) {
 *         std::cout << "GPIO State: " << (gpioState ? "High" : "Low") << std::endl;
 *     } else {
 *         std::cerr << "Failed to read GPIO." << std::endl;
 *     }
 *     return 0;
 * }
 * ```
 * 注意 : 在使用 `GPIOReader` 前，请确保提供的GPIO路径有效，并且具有访问权限。
 *********************************************************************/

#ifndef KKTRAFFIC_GPIOREADER_H
#define KKTRAFFIC_GPIOREADER_H

#include <iostream>
#include <fstream>
#include <string>
namespace LSX_LIB::Config {
    class GPIOReader {
    public:
        /*********************
         * 功能 : 初始化GPIOReader对象并绑定GPIO路径。
         * 参数 : const std::string &gpioPath - GPIO路径。
         * 返回值 : 无。
         * 注意 : 如果路径无效，`hanError()` 会返回 true。
         *********************/
        GPIOReader(const std::string &gpioPath)
                : gpioPath_(gpioPath),
                  valueFilePath_(gpioPath + "/value"),
                  hasError_(false) {
            if (!checkFileExistence(valueFilePath_)) {
                std::cerr << "GPIO value file does not exist." << std::endl;
                hasError_ = true;
            }
        }

        /*********************
         * 功能 : 读取GPIO的当前状态。
         * 返回值 :
         *    - true : 高电平。
         *    - false : 低电平或读取失败。
         * 注意 : 如果初始化失败，直接返回 false。
         *********************/
        bool readGPIOState() {
            bool state = false;
            return tryReadGPIOState(state) && state;
        }

        /// 读取成功返回 true 并写入高/低电平。失败时输出值不变；
        /// hanError() 仍只表示初始化结果，设备热拔出后也须检查本次返回值。
        bool tryReadGPIOState(bool& state) const {
            if (hasError_) return false;
            std::ifstream file(valueFilePath_);
            char value;
            if (!(file >> value) || (value != '0' && value != '1')) return false;
            // sysfs 通常追加换行。只允许空白后缀，拒绝 "10"、"1 0" 和截断 I/O。
            file >> std::ws;
            if (!file.eof() || file.bad()) return false;
            state = value == '1';
            return true;
        }

        /*********************
         * 功能 : 写入GPIO状态。
         * 参数 : bool state - true 表示高电平，false 表示低电平。
         * 返回值 :
         *    - true : value 文件写入、刷新和关闭均成功，不代表已回读引脚电平。
         *    - false : 打开、写入、刷新或关闭失败。
         * 注意 : 如果初始化失败，直接返回 false。
         *********************/
        bool WriteGPIOState(bool state) {
            if (hasError_) {
                return false;
            }
            std::ofstream valueFile(valueFilePath_);
            if (valueFile.is_open()) {
                valueFile.put(state ? '1' : '0');
                valueFile.flush();
                valueFile.close();
                return !valueFile.fail();
            } else {
                std::cerr << "Failed to open GPIO value file for writing" << std::endl;
                return false;
            }
        }

        /*********************
         * 功能 : 检查初始化是否有错误。
         * 返回值 :
         *    - true : 存在错误。
         *    - false : 无错误。
         *********************/
        bool hanError() const {
            return hasError_;
        }

    private:
        /*********************
         * 功能 : 检查文件是否存在。
         * 参数 : const std::string &filePath - 文件路径。
         * 返回值 :
         *    - true : 文件存在。
         *    - false : 文件不存在。
         *********************/
        bool checkFileExistence(const std::string &filePath) {
            std::ifstream file(filePath);
            return file.good();
        }

        std::string gpioPath_; // GPIO路径。
        std::string valueFilePath_; // GPIO值文件路径。
        bool hasError_; // 标志是否有错误。
    };
}
#endif // KKTRAFFIC_GPIOREADER_H
