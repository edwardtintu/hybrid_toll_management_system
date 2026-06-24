# tests/test_vdf.py
"""
Comprehensive VDF Test Suite
Patent Validation: Verifiable Delay Function Implementation

Tests cover:
1. Core VDF computation correctness
2. Wesolowski proof generation and verification
3. VDF chain integrity
4. Timing guarantees and hardware profiling
5. Merkle tree aggregation
6. Edge cases and error handling

Patent Claim Validation:
- Sequential computation (non-parallelizable)
- O(log T) verification complexity
- Hardware-bound timing guarantees
- Tamper-evident transaction ordering
"""

import sys
import os
import time
import json
import hashlib
import unittest
from datetime import datetime

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
sys.path.append(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'backend'))

from backend.vdf_core import (
    VDFCore, VDFProof, VDFChainLink, VDFChainManager,
    get_vdf_timing_profile
)
from backend.vdf_verification import (
    VDFVerifier, VDFSubmission, MerkleTreeAggregator,
    VDFTimingAttestor, VerificationResult
)


class TestVDFCore(unittest.TestCase):
    """Test core VDF functionality."""
    
    def setUp(self):
        """Set up test fixtures."""
        self.vdf = VDFCore(T=100)  # Small T for fast tests
        self.test_input = b"test_transaction_001"
        
    def test_vdf_initialization(self):
        """Test VDF core initializes with correct parameters."""
        self.assertEqual(self.vdf.T, 100)
        self.assertEqual(self.vdf.N.bit_length(), 2048)
        self.assertEqual(self.vdf.G, 3)
        
    def test_vdf_computation_determinism(self):
        """Test VDF produces deterministic output for same input."""
        output1, _ = self.vdf.compute(self.test_input)
        output2, _ = self.vdf.compute(self.test_input)
        self.assertEqual(output1, output2)
        
    def test_vdf_different_inputs(self):
        """Test different inputs produce different outputs."""
        output1, _ = self.vdf.compute(b"input_1")
        output2, _ = self.vdf.compute(b"input_2")
        self.assertNotEqual(output1, output2)
        
    def test_vdf_computation_time(self):
        """Test VDF computation takes measurable time."""
        vdf_slow = VDFCore(T=500)
        _, elapsed = vdf_slow.compute(self.test_input)
        self.assertGreater(elapsed, 0)
        self.assertLess(elapsed, 5000)  # Should complete within 5 seconds
        
    def test_hash_to_group_range(self):
        """Test hash_to_group produces values in valid range [2, N-2]."""
        x = self.vdf._hash_to_group(self.test_input)
        self.assertGreaterEqual(x, 2)
        self.assertLessEqual(x, self.vdf.N - 2)
        
    def test_modular_square(self):
        """Test modular squaring correctness."""
        x = self.vdf._hash_to_group(self.test_input)
        squared = self.vdf._mod_square(x)
        expected = pow(x, 2, self.vdf.N)
        self.assertEqual(squared, expected)


class TestWesolowskiProof(unittest.TestCase):
    """Test Wesolowski proof generation and verification."""
    
    def setUp(self):
        """Set up test fixtures."""
        self.vdf = VDFCore(T=200)
        self.test_input = b"proof_test_input"
        
    def test_proof_generation(self):
        """Test Wesolowski proof is generated correctly."""
        output, _ = self.vdf.compute(self.test_input)
        proof = self.vdf.generate_wesolowski_proof(self.test_input, output)
        
        self.assertIsInstance(proof, VDFProof)
        self.assertEqual(proof.T, 200)
        self.assertEqual(proof.N, self.vdf.N)
        self.assertGreater(proof.pi, 0)
        
    def test_proof_verification_valid(self):
        """Test valid proof verifies successfully."""
        output, _ = self.vdf.compute(self.test_input)
        proof = self.vdf.generate_wesolowski_proof(self.test_input, output)
        
        is_valid = self.vdf.verify_wesolowski_proof(proof)
        self.assertTrue(is_valid)
        
    def test_proof_verification_tampered(self):
        """Test tampered proof fails verification."""
        output, _ = self.vdf.compute(self.test_input)
        proof = self.vdf.generate_wesolowski_proof(self.test_input, output)
        
        # Tamper with proof
        proof.pi = proof.pi + 1
        
        is_valid = self.vdf.verify_wesolowski_proof(proof)
        self.assertFalse(is_valid)
        
    def test_proof_verification_wrong_input(self):
        """Test proof generated with different input fails."""
        output, _ = self.vdf.compute(self.test_input)
        proof = self.vdf.generate_wesolowski_proof(b"different_input", output)
        
        # Try to verify with original input's output
        is_valid = self.vdf.verify_wesolowski_proof(proof)
        # This should fail because proof was generated with different input
        self.assertFalse(is_valid)
        
    def test_proof_serialization(self):
        """Test proof can be serialized and deserialized."""
        output, _ = self.vdf.compute(self.test_input)
        proof = self.vdf.generate_wesolowski_proof(self.test_input, output)
        
        # Serialize to JSON
        json_str = proof.to_json()
        
        # Deserialize
        restored_proof = VDFProof.from_json(json_str)
        
        # Verify restored proof
        self.assertEqual(restored_proof.x, proof.x)
        self.assertEqual(restored_proof.y, proof.y)
        self.assertEqual(restored_proof.pi, proof.pi)
        self.assertEqual(restored_proof.T, proof.T)


class TestVDFChain(unittest.TestCase):
    """Test VDF chain functionality."""
    
    def setUp(self):
        """Set up test fixtures."""
        self.vdf = VDFCore(T=100)
        self.chain_mgr = VDFChainManager(self.vdf)
        
    def test_chain_initialization(self):
        """Test chain initializes correctly."""
        self.assertEqual(len(self.chain_mgr.chain), 0)
        self.assertEqual(self.chain_mgr.chain_index, 0)
        
    def test_add_single_transaction(self):
        """Test adding a single transaction to chain."""
        tx = {'tagUID': 'ABC123', 'amount': 120, 'vehicle': 'CAR'}
        link = self.chain_mgr.add_transaction(tx, 'RDR-001')
        
        self.assertEqual(link.link_index, 0)
        self.assertIsNotNone(link.transaction_hash)
        self.assertIsNotNone(link.previous_hash)
        self.assertEqual(link.verification_status, "VERIFIED")
        
    def test_chain_linkage(self):
        """Test chain links are properly connected."""
        tx1 = {'tagUID': 'ABC123', 'amount': 120}
        tx2 = {'tagUID': 'DEF456', 'amount': 250}
        
        link1 = self.chain_mgr.add_transaction(tx1, 'RDR-001')
        link2 = self.chain_mgr.add_transaction(tx2, 'RDR-001')
        
        # Link 2's previous hash should be hash of link 1
        import hashlib
        expected_prev = hashlib.sha256(link1.to_json().encode()).hexdigest()
        self.assertEqual(link2.previous_hash, expected_prev)
        
    def test_chain_verification_valid(self):
        """Test valid chain verifies successfully."""
        transactions = [
            {'tagUID': f'TAG_{i}', 'amount': 100 + i}
            for i in range(5)
        ]
        
        for tx in transactions:
            self.chain_mgr.add_transaction(tx, 'RDR-001')
        
        is_valid, invalid = self.chain_mgr.verify_chain()
        self.assertTrue(is_valid)
        self.assertEqual(len(invalid), 0)
        
    def test_chain_verification_tampered(self):
        """Test tampered chain fails verification."""
        tx = {'tagUID': 'ABC123', 'amount': 120}
        link = self.chain_mgr.add_transaction(tx, 'RDR-001')
        
        # Tamper with the link
        link.vdf_output = link.vdf_output + 1
        
        is_valid, invalid = self.chain_mgr.verify_chain()
        # Verification should fail due to tampered proof
        self.assertFalse(is_valid)
        
    def test_chain_stats(self):
        """Test chain statistics computation."""
        for i in range(3):
            tx = {'tagUID': f'TAG_{i}', 'amount': 100}
            self.chain_mgr.add_transaction(tx, 'RDR-001')
        
        stats = self.chain_mgr.get_chain_stats()
        
        self.assertEqual(stats['total_links'], 3)
        self.assertGreater(stats['avg_compute_time_ms'], 0)
        self.assertEqual(stats['verified_links'], 3)
        
    def test_chain_export_import(self):
        """Test chain can be exported and imported."""
        tx = {'tagUID': 'ABC123', 'amount': 120}
        self.chain_mgr.add_transaction(tx, 'RDR-001')
        
        # Export
        exported = self.chain_mgr.export_chain()
        
        # Create new manager and import
        new_mgr = VDFChainManager(self.vdf)
        new_mgr.import_chain(exported)
        
        # Verify imported chain
        self.assertEqual(len(new_mgr.chain), 1)
        self.assertEqual(new_mgr.chain[0].transaction_hash, 
                        self.chain_mgr.chain[0].transaction_hash)


class TestVDFVerifier(unittest.TestCase):
    """Test VDF verification service."""
    
    def setUp(self):
        """Set up test fixtures."""
        self.vdf = VDFCore(T=100)
        self.verifier = VDFVerifier(self.vdf)
        
    def test_single_verification(self):
        """Test single proof verification."""
        test_input = b"verification_test"
        output, elapsed = self.vdf.compute(test_input)
        proof = self.vdf.generate_wesolowski_proof(test_input, output)
        
        submission = VDFSubmission(
            reader_id="TEST-001",
            transaction_hash=hashlib.sha256(test_input).hexdigest(),
            vdf_input_hash=hashlib.sha256(test_input).hexdigest(),
            vdf_output=str(output),
            vdf_proof=proof.to_json(),
            iterations=100,
            compute_time_ms=elapsed,
            timestamp=int(time.time()),
            signature="test_sig"
        )
        
        result = self.verifier.verify_single(submission)
        
        self.assertTrue(result.is_valid)
        self.assertGreater(result.verification_time_ms, 0)
        self.assertIsNone(result.error_message)
        
    def test_batch_verification(self):
        """Test batch proof verification."""
        submissions = []
        
        for i in range(5):
            test_input = f"batch_test_{i}".encode()
            output, elapsed = self.vdf.compute(test_input)
            proof = self.vdf.generate_wesolowski_proof(test_input, output)
            
            submissions.append(VDFSubmission(
                reader_id=f"TEST-{i:03d}",
                transaction_hash=hashlib.sha256(test_input).hexdigest(),
                vdf_input_hash=hashlib.sha256(test_input).hexdigest(),
                vdf_output=str(output),
                vdf_proof=proof.to_json(),
                iterations=100,
                compute_time_ms=elapsed,
                timestamp=int(time.time()),
                signature=f"sig_{i}"
            ))
        
        results = self.verifier.verify_batch(submissions)
        
        self.assertEqual(len(results), 5)
        self.assertTrue(all(r.is_valid for r in results))
        
    def test_verification_cache(self):
        """Test verification results are cached."""
        test_input = b"cache_test"
        output, elapsed = self.vdf.compute(test_input)
        proof = self.vdf.generate_wesolowski_proof(test_input, output)
        
        submission = VDFSubmission(
            reader_id="TEST-001",
            transaction_hash=hashlib.sha256(test_input).hexdigest(),
            vdf_input_hash=hashlib.sha256(test_input).hexdigest(),
            vdf_output=str(output),
            vdf_proof=proof.to_json(),
            iterations=100,
            compute_time_ms=elapsed,
            timestamp=int(time.time()),
            signature="test_sig"
        )
        
        # First verification (not cached)
        result1 = self.verifier.verify_single(submission)
        
        # Second verification (should be cached)
        result2 = self.verifier.verify_single(submission)
        
        self.assertTrue(result1.is_valid)
        self.assertTrue(result2.is_valid)
        self.assertTrue(result2.timing_attestation.get('cached', False))


class TestMerkleTreeAggregator(unittest.TestCase):
    """Test Merkle tree aggregation."""
    
    def setUp(self):
        """Set up test fixtures."""
        self.aggregator = MerkleTreeAggregator()
        
    def test_single_leaf(self):
        """Test tree with single leaf."""
        self.aggregator.add_leaf("leaf_1")
        root = self.aggregator.build_tree()
        
        self.assertIsNotNone(root)
        self.assertEqual(len(root), 64)  # SHA256 hex
        
    def test_multiple_leaves(self):
        """Test tree with multiple leaves."""
        for i in range(8):
            self.aggregator.add_leaf(f"leaf_{i}")
        
        root = self.aggregator.build_tree()
        
        self.assertIsNotNone(root)
        self.assertEqual(len(self.aggregator.leaves), 8)
        
    def test_merkle_proof_generation(self):
        """Test Merkle proof generation."""
        for i in range(4):
            self.aggregator.add_leaf(f"leaf_{i}")
        
        self.aggregator.build_tree()
        proof = self.aggregator.get_proof(0)
        
        self.assertEqual(proof.leaf_index, 0)
        self.assertEqual(proof.total_leaves, 4)
        self.assertIsNotNone(proof.merkle_root)
        
    def test_merkle_proof_verification(self):
        """Test Merkle proof verification."""
        for i in range(4):
            self.aggregator.add_leaf(f"leaf_{i}")
        
        root = self.aggregator.build_tree()
        proof = self.aggregator.get_proof(2)
        
        is_valid = self.aggregator.verify_proof(proof)
        self.assertTrue(is_valid)
        
    def test_merkle_proof_tampered(self):
        """Test tampered Merkle proof fails verification."""
        for i in range(4):
            self.aggregator.add_leaf(f"leaf_{i}")
        
        self.aggregator.build_tree()
        proof = self.aggregator.get_proof(1)
        
        # Tamper with proof
        proof.proof_path[0] = "tampered_hash"
        
        is_valid = self.aggregator.verify_proof(proof)
        self.assertFalse(is_valid)
        
    def test_empty_tree(self):
        """Test empty tree handling."""
        root = self.aggregator.build_tree()
        self.assertIsNotNone(root)


class TestTimingAttestor(unittest.TestCase):
    """Test timing attestation."""
    
    def setUp(self):
        """Set up test fixtures."""
        self.attestor = VDFTimingAttestor()
        
    def test_timing_recording(self):
        """Test timing data recording."""
        result = self.attestor.record_timing(
            reader_id="ESP32-001",
            iterations=1000,
            compute_time_ms=45.0
        )
        
        self.assertEqual(result['reader_id'], "ESP32-001")
        self.assertEqual(result['normalized_time_ms'], 45.0)
        self.assertEqual(result['hardware_type'], "ESP32")
        
    def test_hardware_classification(self):
        """Test hardware classification based on timing."""
        # Server timing
        result_server = self.attestor.record_timing("SERVER-001", 1000, 5.0)
        self.assertEqual(result_server['hardware_type'], "SERVER")
        
        # ESP32 timing
        result_esp = self.attestor.record_timing("ESP32-001", 1000, 45.0)
        self.assertEqual(result_esp['hardware_type'], "ESP32")
        
    def test_anomaly_detection_too_fast(self):
        """Test detection of suspiciously fast computation."""
        result = self.attestor.record_timing(
            reader_id="SUSPECT-001",
            iterations=1000,
            compute_time_ms=1.0  # Way too fast
        )
        
        self.assertTrue(result['is_too_fast'])
        self.assertTrue(result['is_anomalous'])
        
    def test_anomaly_detection_too_slow(self):
        """Test detection of suspiciously slow computation."""
        result = self.attestor.record_timing(
            reader_id="SUSPECT-001",
            iterations=1000,
            compute_time_ms=500.0  # Way too slow
        )
        
        self.assertTrue(result['is_too_slow'])


class TestTimingProfile(unittest.TestCase):
    """Test VDF timing profiling."""
    
    def test_timing_profile(self):
        """Test timing profile generation."""
        profile = get_vdf_timing_profile(iterations=500, samples=3)
        
        self.assertEqual(profile['iterations'], 500)
        self.assertGreater(profile['avg_time_ms'], 0)
        self.assertGreaterEqual(profile['max_time_ms'], profile['min_time_ms'])
        
    def test_timing_consistency(self):
        """Test timing is consistent across runs."""
        profile1 = get_vdf_timing_profile(iterations=500, samples=5)
        profile2 = get_vdf_timing_profile(iterations=500, samples=5)
        
        # Times should be similar (within 50%)
        ratio = profile1['avg_time_ms'] / profile2['avg_time_ms']
        self.assertGreater(ratio, 0.5)
        self.assertLess(ratio, 2.0)


class TestEdgeCases(unittest.TestCase):
    """Test edge cases and error handling."""
    
    def test_empty_input(self):
        """Test VDF with empty input."""
        vdf = VDFCore(T=100)
        output, _ = vdf.compute(b"")
        self.assertGreater(output, 0)
        
    def test_large_input(self):
        """Test VDF with large input."""
        vdf = VDFCore(T=100)
        large_input = b"x" * 10000
        output, _ = vdf.compute(large_input)
        self.assertGreater(output, 0)
        
    def test_unicode_input(self):
        """Test VDF with unicode input."""
        vdf = VDFCore(T=100)
        unicode_input = "你好世界".encode('utf-8')
        output, _ = vdf.compute(unicode_input)
        self.assertGreater(output, 0)
        
    def test_iteration_count_zero(self):
        """Test VDF with zero iterations."""
        vdf = VDFCore(T=0)
        output, _ = vdf.compute(b"test")
        self.assertGreater(output, 0)
        
    def test_chain_empty_verification(self):
        """Test verifying empty chain."""
        chain_mgr = VDFChainManager()
        is_valid, invalid = chain_mgr.verify_chain()
        self.assertTrue(is_valid)
        self.assertEqual(len(invalid), 0)


def run_all_tests():
    """Run all VDF tests and print summary."""
    loader = unittest.TestLoader()
    suite = unittest.TestSuite()
    
    # Add all test classes
    suite.addTests(loader.loadTestsFromTestCase(TestVDFCore))
    suite.addTests(loader.loadTestsFromTestCase(TestWesolowskiProof))
    suite.addTests(loader.loadTestsFromTestCase(TestVDFChain))
    suite.addTests(loader.loadTestsFromTestCase(TestVDFVerifier))
    suite.addTests(loader.loadTestsFromTestCase(TestMerkleTreeAggregator))
    suite.addTests(loader.loadTestsFromTestCase(TestTimingAttestor))
    suite.addTests(loader.loadTestsFromTestCase(TestTimingProfile))
    suite.addTests(loader.loadTestsFromTestCase(TestEdgeCases))
    
    # Run tests
    runner = unittest.TextTestRunner(verbosity=2)
    result = runner.run(suite)
    
    # Print summary
    print("\n" + "=" * 60)
    print("VDF TEST SUMMARY")
    print("=" * 60)
    print(f"Tests run: {result.testsRun}")
    print(f"Failures: {len(result.failures)}")
    print(f"Errors: {len(result.errors)}")
    print(f"Success: {result.wasSuccessful()}")
    
    return result.wasSuccessful()


if __name__ == "__main__":
    success = run_all_tests()
    sys.exit(0 if success else 1)
