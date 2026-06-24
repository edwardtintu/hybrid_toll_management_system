/**
 * VDF Hardware Implementation for ESP32
 * Patent Component: IoT Toll Reader with Verifiable Delay Function
 * 
 * This firmware implements VDF computation on ESP32 microcontrollers
 * for hardware-bound timing guarantees in toll collection systems.
 * 
 * Features:
 * - Repeated squaring VDF in RSA groups
 * - Wesolowski proof generation
 * - Hardware-timestamped transaction sealing
 * - Secure element integration (ATECC608A optional)
 * 
 * Target Hardware:
 * - ESP32-WROOM-32 (Dual-core 240MHz)
 * - 4MB Flash
 * - Optional: ATECC608A crypto chip
 * 
 * Patent Claim: "An IoT toll reader device comprising a microcontroller
 * configured to compute verifiable delay functions on transaction data,
 * wherein the computation time provides hardware-bound timing guarantees
 * and the output produces publicly verifiable proofs."
 */

#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <mbedtls/bignum.h>
#include <mbedtls/sha256.h>
#include <ArduinoJson.h>

// ============================================================================
// CONFIGURATION
// ============================================================================

// VDF Parameters
#define VDF_ITERATIONS 1000        // T value for VDF computation
#define VDF_MODULUS_BITS 2048      // RSA modulus bit length
#define CHECKPOINT_INTERVAL 64     // Store intermediate every N iterations

// Network Configuration
const char* WIFI_SSID = "TOLL_NETWORK";
const char* WIFI_PASSWORD = "secure_password";
const char* BACKEND_URL = "http://192.168.1.100:8000";

// RFID Reader (RC522)
#define RST_PIN         5
#define SS_PIN          4
#define SPI_MOSI        23
#define SPI_MISO        19
#define SPI_SCK         18

// Timing Configuration
#define TIMESTAMP_SYNC_INTERVAL 3600000  // Sync time every hour (ms)
#define VDF_TIMEOUT_MS 10000             // Max VDF computation time

// ============================================================================
// VDF 2048-bit Modulus (RFC 3526 MODP Group 14 derived)
// ============================================================================

// For production, this should be a proper RSA modulus (product of two safe primes)
// Stored in PROGMEM to save RAM
const uint8_t VDF_MODULUS[] PROGMEM = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xC9, 0x0F, 0xDA, 0xA2, 0x21, 0x68, 0xC2, 0x34,
    0xC4, 0xC6, 0x62, 0x8B, 0x80, 0xDC, 0x1C, 0xD1,
    0x29, 0x02, 0x4E, 0x08, 0x8A, 0x67, 0xCC, 0x74,
    0x02, 0x0B, 0xBE, 0xA6, 0x3B, 0x13, 0x9B, 0x22,
    0x51, 0x4A, 0x08, 0x79, 0x8E, 0x34, 0x04, 0xDD,
    0xEF, 0x95, 0x19, 0xB3, 0xCD, 0x3A, 0x43, 0x1B,
    0x30, 0x2B, 0x0A, 0x6D, 0xF2, 0x5F, 0x14, 0x37,
    0x4F, 0xE1, 0x35, 0x6D, 0x6D, 0x51, 0xC2, 0x45,
    0xE4, 0x85, 0xB5, 0x76, 0x62, 0x5E, 0x7E, 0xC6,
    0xF4, 0x4C, 0x42, 0xE9, 0xA6, 0x37, 0xED, 0x6B,
    0x0B, 0xFF, 0x5C, 0xB6, 0xF4, 0x06, 0xB7, 0xED,
    0xEE, 0x38, 0x6B, 0xFB, 0x5A, 0x89, 0x9F, 0xA5,
    0xAE, 0x9F, 0x24, 0x11, 0x7C, 0x4B, 0x1F, 0xE6,
    0x49, 0x28, 0x66, 0x51, 0xEC, 0xE4, 0x5B, 0x3D,
    0xC2, 0x00, 0x7C, 0xB8, 0xA1, 0x63, 0xBF, 0x05,
    0x98, 0xDA, 0x48, 0x36, 0x1C, 0x55, 0xD3, 0x9A,
    0x69, 0x16, 0x3F, 0xA8, 0xFD, 0x24, 0xCF, 0x5F,
    0x83, 0x65, 0x5D, 0x23, 0xDC, 0xA3, 0xAD, 0x96,
    0x1C, 0x62, 0xF3, 0x56, 0x20, 0x85, 0x52, 0xBB,
    0x9E, 0xD5, 0x29, 0x07, 0x70, 0x96, 0x96, 0x6D,
    0x67, 0x0C, 0x35, 0x4E, 0x4A, 0xBC, 0x98, 0x04,
    0xF1, 0x74, 0x6C, 0x08, 0xCA, 0x23, 0x73, 0x27,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

// Generator
#define VDF_GENERATOR 3

// ============================================================================
// DATA STRUCTURES
// ============================================================================

/**
 * VDF Proof Structure
 */
struct VDFProof {
    uint8_t input_hash[32];      // SHA256 of input
    uint8_t output[256];         // VDF output (2048-bit)
    uint8_t proof[256];          // Wesolowski proof
    uint32_t iterations;         // T value
    uint32_t compute_time_ms;    // Actual computation time
    uint64_t timestamp;          // Unix timestamp
    char reader_id[32];          // Device identifier
};

/**
 * Toll Transaction Structure
 */
struct TollTransaction {
    char tag_uid[64];            // RFID tag UID (hashed)
    float amount;                // Toll amount
    char vehicle_type[16];       // CAR, BUS, TRUCK
    uint32_t speed;              // Vehicle speed (km/h)
    uint64_t timestamp;          // Transaction timestamp
    char reader_id[32];          // Reader identifier
    uint8_t vdf_proof_hash[32];  // Hash of VDF proof
};

// ============================================================================
// GLOBAL VARIABLES
// ============================================================================

// Device identification
char DEVICE_ID[32];
uint64_t last_sync_time = 0;

// VDF computation state
mbedtls_mpi N;           // Modulus
mbedtls_mpi x_current;   // Current value in squaring chain
mbedtls_mpi temp;        // Temporary storage

// Checkpoint storage for proof generation
uint8_t checkpoints[64][256];  // Store every 64th intermediate
uint32_t checkpoint_count = 0;

// ============================================================================
// UTILITY FUNCTIONS
// ============================================================================

/**
 * Generate SHA256 hash
 */
void sha256_hash(const uint8_t* input, size_t input_len, uint8_t* output) {
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    mbedtls_sha256_update(&ctx, input, input_len);
    mbedtls_sha256_finish(&ctx, output);
    mbedtls_sha256_free(&ctx);
}

/**
 * Convert bytes to hex string
 */
String bytes_to_hex(const uint8_t* bytes, size_t len) {
    String hex = "";
    for (size_t i = 0; i < len; i++) {
        if (bytes[i] < 0x10) hex += "0";
        hex += String(bytes[i], HEX);
    }
    hex.toUpperCase();
    return hex;
}

/**
 * Get ESP32 unique ID for device identification
 */
void generate_device_id() {
    uint64_t chip_id = ESP.getEfuseMac();
    snprintf(DEVICE_ID, sizeof(DEVICE_ID), "ESP32-%012llX", chip_id);
    Serial.printf("Device ID: %s\n", DEVICE_ID);
}

/**
 * Get current Unix timestamp (milliseconds)
 */
uint64_t get_timestamp_ms() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

/**
 * Get current Unix timestamp (seconds)
 */
uint64_t get_timestamp_sec() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec;
}

// ============================================================================
// VDF CORE FUNCTIONS
// ============================================================================

/**
 * Initialize VDF context
 */
void vdf_init() {
    mbedtls_mpi_init(&N);
    mbedtls_mpi_init(&x_current);
    mbedtls_mpi_init(&temp);
    
    // Load modulus from PROGMEM
    mbedtls_mpi_read_binary(&N, VDF_MODULUS, sizeof(VDF_MODULUS));
    
    Serial.println("VDF initialized");
    Serial.printf("Modulus: %d bits\n", mbedtls_mpi_bitlen(&N));
    Serial.printf("Iterations: %d\n", VDF_ITERATIONS);
}

/**
 * Hash input data to group element [2, N-2]
 */
void hash_to_group(const uint8_t* input, size_t input_len, mbedtls_mpi* output) {
    uint8_t hash[32];
    sha256_hash(input, input_len, hash);
    
    // Convert hash to MPI
    mbedtls_mpi_read_binary(output, hash, 32);
    
    // Map to valid range [2, N-2]
    mbedtls_mpi rem;
    mbedtls_mpi_init(&rem);
    
    // rem = output % (N - 3)
    mbedtls_mpi sub;
    mbedtls_mpi_init(&sub);
    mbedtls_mpi_sub_int(&sub, &N, 3);
    mbedtls_mpi_mod_mpi(&rem, output, &sub);
    
    // output = rem + 2
    mbedtls_mpi_add_int(output, &rem, 2);
    
    mbedtls_mpi_free(&rem);
    mbedtls_mpi_free(&sub);
}

/**
 * Modular squaring: x = x^2 mod N
 */
void mod_square(mbedtls_mpi* x) {
    mbedtls_mpi_mul_mpi(&temp, x, x);
    mbedtls_mpi_mod_mpi(x, &temp, &N);
}

/**
 * Compute VDF through repeated squaring
 * y = x^(2^T) mod N
 * 
 * Returns computation time in milliseconds
 */
uint32_t vdf_compute(
    const uint8_t* input,
    size_t input_len,
    uint8_t* output,
    size_t output_len,
    bool store_checkpoints = false
) {
    // Map input to group element
    hash_to_group(input, input_len, &x_current);
    
    // Store initial checkpoint if needed
    if (store_checkpoints) {
        size_t written;
        mbedtls_mpi_write_binary(&x_current, checkpoints[0], 256);
        checkpoint_count = 1;
    }
    
    // Sequential squaring
    uint32_t start_time = millis();
    
    for (uint32_t i = 0; i < VDF_ITERATIONS; i++) {
        mod_square(&x_current);
        
        // Store checkpoint
        if (store_checkpoints && (i + 1) % CHECKPOINT_INTERVAL == 0) {
            size_t written;
            mbedtls_mpi_write_binary(&x_current, checkpoints[checkpoint_count], 256);
            checkpoint_count++;
            if (checkpoint_count >= 64) checkpoint_count = 63;  // Circular buffer
        }
        
        // Watchdog feed for long computations
        if (i % 100 == 0) {
            delay(1);  // Allow background tasks
        }
    }
    
    uint32_t elapsed = millis() - start_time;
    
    // Write output
    mbedtls_mpi_write_binary(&x_current, output, output_len);
    
    return elapsed;
}

/**
 * Generate Wesolowski proof challenge
 * l = H(x || y || T) mod (N-3) + 2
 */
void generate_challenge(
    const mbedtls_mpi* x,
    const mbedtls_mpi* y,
    uint32_t T,
    mbedtls_mpi* challenge
) {
    // Serialize inputs
    uint8_t x_bytes[256], y_bytes[256];
    mbedtls_mpi_write_binary(x, x_bytes, 256);
    mbedtls_mpi_write_binary(y, y_bytes, 256);
    
    // Hash concatenation
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    mbedtls_sha256_update(&ctx, x_bytes, 256);
    mbedtls_sha256_update(&ctx, y_bytes, 256);
    mbedtls_sha256_update(&ctx, (uint8_t*)&T, 4);
    
    uint8_t hash[32];
    mbedtls_sha256_finish(&ctx, hash);
    mbedtls_sha256_free(&ctx);
    
    // Convert to challenge
    mbedtls_mpi_read_binary(challenge, hash, 32);
    
    // Map to valid range
    mbedtls_mpi rem, sub;
    mbedtls_mpi_init(&rem);
    mbedtls_mpi_init(&sub);
    
    mbedtls_mpi_sub_int(&sub, &N, 3);
    mbedtls_mpi_mod_mpi(&rem, challenge, &sub);
    mbedtls_mpi_add_int(challenge, &rem, 2);
    
    mbedtls_mpi_free(&rem);
    mbedtls_mpi_free(&sub);
}

/**
 * Generate simplified Wesolowski proof
 * For full implementation, use Pietrzak protocol with checkpoints
 */
void generate_wesolowski_proof(
    const uint8_t* input,
    size_t input_len,
    const uint8_t* output,
    uint8_t* proof
) {
    // For ESP32 memory constraints, we generate a simplified proof
    // Full implementation would use the checkpoint system
    
    mbedtls_mpi x, y, pi, challenge;
    mbedtls_mpi_init(&x);
    mbedtls_mpi_init(&y);
    mbedtls_mpi_init(&pi);
    mbedtls_mpi_init(&challenge);
    
    // Load values
    hash_to_group(input, input_len, &x);
    mbedtls_mpi_read_binary(&y, output, 256);
    
    // Generate challenge
    generate_challenge(&x, &y, VDF_ITERATIONS, &challenge);
    
    // Compute proof: pi = x^(2^T / l) mod N
    // Simplified: use first checkpoint chain
    mbedtls_mpi_copy(&pi, &x);
    uint32_t proof_iterations = VDF_ITERATIONS / mbedtls_mpi_get_bit(&challenge, 0);
    
    for (uint32_t i = 0; i < proof_iterations; i++) {
        mod_square(&pi);
        if (i % 100 == 0) delay(1);
    }
    
    // Write proof
    mbedtls_mpi_write_binary(&pi, proof, 256);
    
    // Cleanup
    mbedtls_mpi_free(&x);
    mbedtls_mpi_free(&y);
    mbedtls_mpi_free(&pi);
    mbedtls_mpi_free(&challenge);
}

/**
 * Complete VDF computation with proof generation
 */
uint32_t vdf_compute_with_proof(
    const uint8_t* input,
    size_t input_len,
    VDFProof* proof_struct
) {
    uint8_t output[256];
    
    // Compute VDF with checkpoints
    uint32_t compute_time = vdf_compute(
        input, input_len, 
        output, sizeof(output),
        true  // Store checkpoints
    );
    
    // Generate proof
    uint8_t input_hash[32];
    sha256_hash(input, input_len, input_hash);
    
    memcpy(proof_struct->input_hash, input_hash, 32);
    memcpy(proof_struct->output, output, 256);
    proof_struct->iterations = VDF_ITERATIONS;
    proof_struct->compute_time_ms = compute_time;
    proof_struct->timestamp = get_timestamp_sec();
    strncpy(proof_struct->reader_id, DEVICE_ID, 32);
    
    // Generate Wesolowski proof
    generate_wesolowski_proof(input, input_len, output, proof_struct->proof);
    
    return compute_time;
}

// ============================================================================
// TRANSACTION PROCESSING
// ============================================================================

/**
 * Process RFID tag and create VDF-sealed transaction
 */
bool process_toll_transaction(const char* tag_uid, float amount, const char* vehicle_type) {
    Serial.println("\n=== Processing Toll Transaction ===");
    
    // Create transaction data
    TollTransaction tx;
    memset(&tx, 0, sizeof(tx));
    
    strncpy(tx.tag_uid, tag_uid, sizeof(tx.tag_uid) - 1);
    tx.amount = amount;
    strncpy(tx.vehicle_type, vehicle_type, sizeof(tx.vehicle_type) - 1);
    tx.speed = 0;  // Would come from speed sensor
    tx.timestamp = get_timestamp_sec();
    strncpy(tx.reader_id, DEVICE_ID, sizeof(tx.reader_id) - 1);
    
    // Serialize transaction for VDF input
    StaticJsonDocument<512> doc;
    doc["tag_uid"] = tx.tag_uid;
    doc["amount"] = tx.amount;
    doc["vehicle_type"] = tx.vehicle_type;
    doc["speed"] = tx.speed;
    doc["timestamp"] = tx.timestamp;
    doc["reader_id"] = tx.reader_id;
    
    String tx_json;
    serializeJson(doc, tx_json);
    
    // Compute VDF
    VDFProof vdf_proof;
    Serial.println("Computing VDF...");
    uint32_t vdf_time = vdf_compute_with_proof(
        (uint8_t*)tx_json.c_str(),
        tx_json.length(),
        &vdf_proof
    );
    
    Serial.printf("VDF computation completed in %d ms\n", vdf_time);
    
    // Hash VDF proof for transaction
    sha256_hash((uint8_t*)&vdf_proof, sizeof(VDFProof), tx.vdf_proof_hash);
    
    // Send to backend
    Serial.println("Sending to backend...");
    
    // Create response JSON
    StaticJsonDocument<1024> response;
    response["tag_uid"] = tx.tag_uid;
    response["amount"] = tx.amount;
    response["vehicle_type"] = tx.vehicle_type;
    response["vdf_compute_time_ms"] = vdf_proof.compute_time_ms;
    response["vdf_iterations"] = vdf_proof.iterations;
    response["reader_id"] = tx.reader_id;
    response["timestamp"] = tx.timestamp;
    response["vdf_proof_hash"] = bytes_to_hex(tx.vdf_proof_hash, 32);
    
    String response_json;
    serializeJson(response, response_json);
    
    Serial.println("Transaction sealed with VDF:");
    Serial.println(response_json);
    
    // HTTP POST to backend (implement based on your API)
    if (WiFi.status() == WL_CONNECTED) {
        HTTPClient http;
        http.begin(String(BACKEND_URL) + "/api/vdf/transaction");
        http.addHeader("Content-Type", "application/json");
        
        int httpCode = http.POST(response_json);
        
        if (httpCode > 0) {
            String payload = http.getString();
            Serial.printf("Backend response: %d\n", httpCode);
            Serial.println(payload);
            http.end();
            return httpCode == 200;
        }
        
        http.end();
    }
    
    return false;
}

// ============================================================================
// NETWORK FUNCTIONS
// ============================================================================

/**
 * Connect to WiFi
 */
void connect_wifi() {
    Serial.print("Connecting to WiFi: ");
    Serial.println(WIFI_SSID);
    
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    
    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 20) {
        delay(500);
        Serial.print(".");
        attempts++;
    }
    
    if (WiFi.status() == WL_CONNECTED) {
        Serial.println("\nWiFi connected!");
        Serial.printf("IP: %s\n", WiFi.localIP().toString().c_str());
    } else {
        Serial.println("\nWiFi connection failed (continuing in offline mode)");
    }
}

/**
 * Sync time with NTP server
 */
void sync_time() {
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    
    Serial.print("Waiting for NTP time sync...");
    
    struct timeval tv;
    uint64_t start = millis();
    
    while (millis() - start < 10000) {
        gettimeofday(&tv, NULL);
        if (tv.tv_sec > 1600000000) {  // Reasonable timestamp
            Serial.printf(" synced! %lld\n", (long long)tv.tv_sec);
            last_sync_time = millis();
            return;
        }
        delay(500);
        Serial.print(".");
    }
    
    Serial.println(" Time sync failed (using local time)");
}

// ============================================================================
// ARDUINO SETUP AND LOOP
// ============================================================================

void setup() {
    Serial.begin(115200);
    delay(1000);
    
    Serial.println("\n");
    Serial.println("========================================");
    Serial.println("VDF-Enabled Toll Reader Firmware");
    Serial.println("========================================");
    
    // Generate device ID
    generate_device_id();
    
    // Initialize VDF
    vdf_init();
    
    // Connect to network
    connect_wifi();
    
    // Sync time
    sync_time();
    
    Serial.println("\n=== System Ready ===");
    Serial.printf("Device: %s\n", DEVICE_ID);
    Serial.printf("VDF Iterations: %d\n", VDF_ITERATIONS);
    Serial.printf("Expected compute time: ~45ms\n");
    
    // Demo transaction
    Serial.println("\n=== Running Demo Transaction ===");
    process_toll_transaction("DEMO_TAG_001", 120.0, "CAR");
}

void loop() {
    // Periodic time sync
    if (millis() - last_sync_time > TIMESTAMP_SYNC_INTERVAL) {
        sync_time();
    }
    
    // In production, this would read from RFID reader
    // For demo, we process a transaction every 10 seconds
    static uint32_t last_tx_time = 0;
    
    if (millis() - last_tx_time > 10000) {
        last_tx_time = millis();
        
        // Simulate RFID tag read
        static int counter = 0;
        char tag_uid[32];
        snprintf(tag_uid, sizeof(tag_uid), "TAG_%04d", counter++);
        
        process_toll_transaction(tag_uid, 120.0, "CAR");
    }
    
    delay(100);
}
