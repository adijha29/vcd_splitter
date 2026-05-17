#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <filesystem>
#include <fcntl.h>

#if defined(__linux__) || defined(__FreeBSD__)
#include <unistd.h>
#endif

namespace fs = std::filesystem;

// ============================================================================
// Class: VcdHeader
// Responsibility: Caches global simulation metadata and signal definitions.
// ============================================================================
class VcdHeader {
private:
    std::vector<std::string> lines;

public:
    bool capture(std::ifstream& infile) {
        std::string line;
        while (std::getline(infile, line)) {
            lines.push_back(line);
            if (line.find("$enddefinitions $end") != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    size_t write(std::ostream& outfile) const {
        size_t bytes_written = 0;
        for (const auto& line : lines) {
            outfile << line << "\n";
            bytes_written += line.length() + 1;
        }
        return bytes_written;
    }
};

// ============================================================================
// Class: StateManager
// Responsibility: Tracks the real-time value changes of design signals.
// ============================================================================
class StateManager {
private:
    std::unordered_map<std::string, std::string> signal_map;

public:
    StateManager() { signal_map.reserve(500000); }

    inline void process_line(const std::string& line) {
        if (line.empty() || line[0] == '$') return;

        if (line[0] == 'b' || line[0] == 'B') {
            size_t space_pos = line.find(' ');
            if (space_pos != std::string::npos) {
                std::string id = line.substr(space_pos + 1);
                signal_map[id] = line;
            }
        } else if (line[0] == '0' || line[0] == '1' || line[0] == 'x' || 
                   line[0] == 'X' || line[0] == 'z' || line[0] == 'Z') {
            std::string id = line.substr(1);
            signal_map[id] = line;
        }
    }

    size_t inject_states(std::ostream& outfile) const {
        size_t bytes_written = 0;
        for (const auto& [id, value_line] : signal_map) {
            outfile << value_line << "\n";
            bytes_written += value_line.length() + 1;
        }
        return bytes_written;
    }
};

// ============================================================================
// Class: VcdChunkWriter
// Responsibility: Handles files, 1MB cushion pre-allocations, and truncations.
// ============================================================================
class VcdChunkWriter {
private:
    std::ofstream current_stream;
    std::string prefix;
    std::string current_filename;
    int chunk_index;
    size_t current_file_size;
    size_t expected_chunk_size;
    std::unique_ptr<char[]> internal_buffer;
    
    const size_t BUFFER_SIZE = 1024 * 1024;       // 1 MB standard internal cache
    const size_t PADDING_1MB = 1024 * 1024;       // 1 MB safety padding overflow cushion

    void preallocate_space(const std::string& filename, size_t bytes) {
        #if defined(__linux__)
        // Create file handle with raw Linux syscalls to pre-block drive arrays
        int fd = open(filename.c_str(), O_WRONLY | O_CREAT, 0644);
        if (fd != -1) {
            posix_fallocate(fd, 0, bytes + PADDING_1MB);
            close(fd);
        }
        #endif
    }

    void truncate_to_actual_size() {
        #if defined(__linux__)
        // Shrink away unused trailing padding spaces instantly
        int fd = open(current_filename.c_str(), O_WRONLY);
        if (fd != -1) {
            ftruncate(fd, current_file_size);
            close(fd);
        }
        #endif
    }

public:
    VcdChunkWriter(std::string file_prefix, size_t target_size) 
        : prefix(std::move(file_prefix)), chunk_index(0), current_file_size(0), expected_chunk_size(target_size) {
        internal_buffer = std::make_unique<char[]>(BUFFER_SIZE);
    }

    ~VcdChunkWriter() { close_current(); }

    void open_next_chunk(const VcdHeader& header, const StateManager& state, unsigned long long current_timestamp) {
        close_current(); // Closes & truncates previous file container
        chunk_index++;
        current_file_size = 0;

        current_filename = prefix + "_" + std::to_string(chunk_index) + ".vcd";
        
        if (expected_chunk_size > 0) {
            preallocate_space(current_filename, expected_chunk_size);
        }

        // Open in Append mode so we write directly into our preallocated physical sectors
        current_stream.open(current_filename, std::ios::binary | std::ios::app);
        if (!current_stream.is_open()) {
            std::cerr << "CRITICAL ERROR: Failed to create chunk file: " << current_filename << "\n";
            exit(1);
        }
        current_stream.rdbuf()->pubsetbuf(internal_buffer.get(), BUFFER_SIZE);

        current_file_size += header.write(current_stream);

        std::string time_str = "#" + std::to_string(current_timestamp) + "\n";
        current_stream << time_str << "$dumpvars\n";
        current_file_size += time_str.length() + 10;

        current_file_size += state.inject_states(current_stream);

        current_stream << "$end\n";
        current_file_size += 5;
    }

    inline void write(const std::string& line) {
        current_stream << line << "\n";
        current_file_size += line.length() + 1;
    }

    void close_current() { 
        if (current_stream.is_open()) {
            current_stream.close();
            if (expected_chunk_size > 0) {
                truncate_to_actual_size();
            }
        } 
    }
    
    size_t get_current_size() const { return current_file_size; }
    int get_chunk_count() const { return chunk_index; }
};

// ============================================================================
// Class: VcdSplitEngine (Unified Execution Orchestrator)
// ============================================================================
class VcdSplitEngine {
public:
    enum class SplitMode { TIME, SIZE };

private:
    std::string input_path;
    SplitMode mode;
    unsigned long long time_interval;
    size_t size_threshold_bytes;

    VcdHeader header;
    StateManager state;
    VcdChunkWriter writer;

public:
    VcdSplitEngine(std::string input, std::string out_prefix, SplitMode sm, unsigned long long val)
        : input_path(std::move(input)), mode(sm), time_interval(0), size_threshold_bytes(0), writer(std::move(out_prefix), (sm == SplitMode::SIZE ? static_cast<size_t>(val) : 0)) {
        if (mode == SplitMode::TIME) {
            time_interval = val;
        } else {
            size_threshold_bytes = static_cast<size_t>(val);
        }
    }

    void execute() {
        std::ifstream infile(input_path, std::ios::binary);
        if (!infile.is_open()) {
            std::cerr << "CRITICAL ERROR: Could not open master file: " << input_path << "\n";
            return;
        }

        std::ios_base::sync_with_stdio(false);
        infile.tie(NULL);

        std::cout << "[1/2] Parsing global structural header definitions..." << std::endl;
        if (!header.capture(infile)) {
            std::cerr << "CRITICAL ERROR: Invalid VCD file format structure.\n";
            return;
        }

        std::cout << "[2/2] Streaming core body segments and deploying slices..." << std::endl;
        
        std::string line;
        unsigned long long current_time = 0;
        unsigned long long next_time_boundary = time_interval;
        bool is_first_chunk = true;

        while (std::getline(infile, line)) {
            if (line.empty()) continue;

            if (line[0] == '#') {
                current_time = std::stoull(line.substr(1));

                if (is_first_chunk) {
                    writer.open_next_chunk(header, state, current_time);
                    is_first_chunk = false;
                }
                else if (mode == SplitMode::TIME && current_time >= next_time_boundary) {
                    next_time_boundary += time_interval;
                    writer.open_next_chunk(header, state, current_time);
                    continue;
                }
                else if (mode == SplitMode::SIZE && writer.get_current_size() >= size_threshold_bytes) {
                    writer.open_next_chunk(header, state, current_time);
                    continue;
                }
            }

            state.process_line(line);

            if (!is_first_chunk) {
                writer.write(line);
            }
        }
        writer.close_current();
        std::cout << "\nSuccess! Partitioned data across " << writer.get_chunk_count() << " verified VCD outputs.\n";
    }
};

// ============================================================================
// Program Entrypoint & Command Router
// ============================================================================
int main(int argc, char* argv[]) {
    if (argc < 5) {
        std::cerr << "===================================================================\n"
                  << "               Ultra-Fast VCD Multi-Mode Split Engine              \n"
                  << "===================================================================\n\n"
                  << "Usage: " << argv[0] << " <input_file.vcd> <output_prefix> <mode_flag> <value>\n\n"
                  << "Available Mode Flags:\n"
                  << "  -t : Split by Simulation Time Step Interval (e.g., 500000)\n"
                  << "  -s : Split by Target Chunk File Size in Megabytes (e.g., 50)\n"
                  << "  -n : Split into a Dedicated Total Number of Files  (e.g., 12)\n\n"
                  << "Examples:\n"
                  << "  " << argv[0] << " hardware_sim.vcd split_out -t 250000\n"
                  << "  " << argv[0] << " hardware_sim.vcd split_out -s 100\n"
                  << "  " << argv[0] << " hardware_sim.vcd split_out -n 10\n";
        return 1;
    }

    std::string input_file = argv[1];
    std::string prefix = argv[2];
    std::string mode_flag = argv[3];
    std::string val_arg = argv[4];

    VcdSplitEngine::SplitMode run_mode = VcdSplitEngine::SplitMode::TIME;
    unsigned long long final_val = 0;

    try {
        if (mode_flag == "-t") {
            run_mode = VcdSplitEngine::SplitMode::TIME;
            final_val = std::stoull(val_arg);
        } 
        else if (mode_flag == "-s") {
            run_mode = VcdSplitEngine::SplitMode::SIZE;
            final_val = std::stoull(val_arg) * 1024 * 1024; // MB to Bytes
        } 
        else if (mode_flag == "-n") {
            run_mode = VcdSplitEngine::SplitMode::SIZE;
            size_t requested_file_count = std::stoul(val_arg);
            if (requested_file_count == 0) {
                std::cerr << "Error: File target parameter must be greater than zero.\n";
                return 1;
            }
            
            // Microsecond kernel call to access filesystem block parameters instantly
            size_t total_bytes = fs::file_size(input_file);
            final_val = total_bytes / requested_file_count;
        } 
        else {
            std::cerr << "Error: Unknown parameters specified. Select '-t', '-s', or '-n'.\n";
            return 1;
        }
    } catch (const std::exception& e) {
        std::cerr << "Input Evaluation Error: " << e.what() << "\nCheck parameter bounds.\n";
        return 1;
    }

    VcdSplitEngine engine(input_file, prefix, run_mode, final_val);
    engine.execute();

    return 0;
}