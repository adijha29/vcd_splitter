import os
import sys
import random
import time

def generate_random_block(signal_ids, start_timestamp, target_block_size=16 * 1024 * 1024):
    """
    Generates a unique 16 MB chunk of text populated with randomized,
    valid VCD signal transitions and sequential timestamp milestones.
    """
    block_lines = []
    current_time = start_timestamp
    scalar_values = ['0', '1', 'x', 'z', 'X', 'Z']
    
    # Calculate an approximate string length target to hit 16MB in RAM
    current_estimated_size = 0
    
    while current_estimated_size < target_block_size:
        current_time += random.randint(5, 25)
        time_str = f"#{current_time}\n"
        block_lines.append(time_str)
        current_estimated_size += len(time_str)
        
        # Select a random subset of signals to toggle inside this time frame
        num_toggles = random.randint(5, 30)
        chosen_signals = random.sample(signal_ids, min(num_toggles, len(signal_ids)))
        
        for sig in chosen_signals:
            if random.random() < 0.85:
                # 85% chance to output a fast scalar change (e.g., 1sig_4)
                val = random.choice(scalar_values)
                line = f"{val}{sig}\n"
            else:
                # 15% chance to output a vector/bus change (e.g., b1101 sig_4)
                vec_val = bin(random.randint(0, 255))[2:]
                line = f"b{vec_val} {sig}\n"
                
            block_lines.append(line)
            current_estimated_size += len(line)
            
    return "".join(block_lines), current_time

def run_generator():
    print("===================================================================")
    print("         High-Speed Randomized VCD Benchmarking Generator          ")
    print("===================================================================\n")

    # User Inputs with safe defaults
    try:
        target_size_gb = float(input("Enter target file size in GB (e.g., 200 or 0.5): ") or "200")
        num_signals = int(input("Enter number of signals in design scope (e.g., 500000): ") or "500000")
        output_path = input("Enter output filename (default: dummy_test.vcd): ") or "dummy_test.vcd"
    except ValueError:
        print("Invalid inputs detected. Exiting program.")
        return

    target_bytes = int(target_size_gb * 1024 * 1024 * 1024)
    
    print("\n-------------------------------------------------------------------")
    print(f"Target Size     : {target_size_gb} GB ({target_bytes:,} bytes)")
    print(f"Design Signals  : {num_signals:,} unique identifiers")
    print(f"Target Destination : {os.path.abspath(output_path)}")
    print("-------------------------------------------------------------------\n")

    start_time = time.time()

    # 1. Generate unique Signal Token IDs (e.g., S_0, S_1...)
    print("[1/3] Generating unique signal identifier strings...")
    signal_ids = [f"S_{i}" for i in range(num_signals)]
    
    print("[2/3] Building global VCD definitions header...")
    with open(output_path, "w", encoding="ascii") as f:
        # Write standard structural headers
        f.write("$date\n   Mon May 18 19:00:00 2026\n$end\n")
        f.write("$version\n   Randomized EDA Stream Benchmarking Generator v2.0\n$end\n")
        f.write("$timescale\n   1ps\n$end\n")
        f.write("$scope module top_level_dut $end\n")
        
        # Inject user defined variables tracking lines
        for sig in signal_ids:
            f.write(f"$var reg 1 {sig} {sig} $end\n")
            
        f.write("$upscope $end\n")
        f.write("$enddefinitions $end\n")
        
        # Initial variable states snapshot
        f.write("$dumpvars\n")
        for sig in signal_ids:
            f.write(f"x{sig}\n")
        f.write("$end\n")
        
        f.flush()
        bytes_written = f.tell()
        
        # 2. Main Streaming Engine Block
        print("[3/3] Streaming randomized simulation blocks directly to storage...")
        sim_timestamp = 0
        last_reported_gb = 0
        block_count = 0
        BLOCK_SIZE_16MB = 16 * 1024 * 1024

        while bytes_written < target_bytes:
            # Generate a fresh, entirely unique 16MB string in memory 
            chunk_buffer, sim_timestamp = generate_random_block(signal_ids, sim_timestamp, BLOCK_SIZE_16MB)
            
            f.write(chunk_buffer)
            bytes_written += len(chunk_buffer)
            block_count += 1
            
            # Real-time velocity tracking telemetry
            current_gb = int(bytes_written / (1024 * 1024 * 1024))
            if current_gb > last_reported_gb:
                elapsed = time.time() - start_time
                velocity = (bytes_written / (1024 * 1024)) / elapsed
                print(f" -> Progress: {current_gb} GB written [Blocks compiled: {block_count}] (Velocity: {velocity:.2f} MB/s)")
                last_reported_gb = current_gb

    total_time = time.time() - start_time
    print("\n===================================================================")
    print("Generation Completed Successfully!")
    print(f"Total processing runtime duration : {total_time:.2f} seconds")
    print(f"Average Write Throughput Output   : {((bytes_written / (1024*1024)) / total_time):.2f} MB/s")
    print("===================================================================")

if __name__ == "__main__":
    run_generator()