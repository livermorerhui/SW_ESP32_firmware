package com.sonicwave.protocol

import kotlin.math.abs
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNotNull
import kotlin.test.assertTrue

class CalibrationComparisonEngineTest {
    @Test
    fun distanceConversionUsesFirmwareRuntimeDivisor() {
        assertEquals(1.25f, calibrationDistanceMmToRuntime(125.0f))
    }

    @Test
    fun linearFitRecoversSimpleLine() {
        val result = CalibrationComparisonEngine.compare(
            samples = listOf(
                sample(distanceRuntime = 1.0f, weightKg = 0.0f),
                sample(distanceRuntime = 1.5f, weightKg = 2.0f),
                sample(distanceRuntime = 2.0f, weightKg = 4.0f),
                sample(distanceRuntime = 2.5f, weightKg = 6.0f),
            ),
        )

        val linear = result.linear
        assertTrue(linear.isAvailable)
        val coefficients = assertNotNull(linear.coefficients)
        val metrics = assertNotNull(linear.metrics)
        assertNear(1.0f, coefficients.referenceDistance)
        assertNear(0.0f, coefficients.c0)
        assertNear(4.0f, coefficients.c1)
        assertNear(0.0f, coefficients.c2)
        assertNear(0.0f, metrics.meanAbsoluteErrorKg)
        assertNear(0.0f, metrics.maxAbsoluteErrorKg)
    }

    @Test
    fun quadraticFitRecoversSimpleParabola() {
        val result = CalibrationComparisonEngine.compare(
            samples = listOf(
                sample(distanceRuntime = 1.0f, weightKg = 0.0f),
                sample(distanceRuntime = 1.5f, weightKg = 1.625f),
                sample(distanceRuntime = 2.0f, weightKg = 3.5f),
                sample(distanceRuntime = 3.0f, weightKg = 8.0f),
                sample(distanceRuntime = 4.0f, weightKg = 13.5f),
            ),
        )

        val quadratic = result.quadratic
        assertTrue(quadratic.isAvailable)
        val coefficients = assertNotNull(quadratic.coefficients)
        assertNear(1.0f, coefficients.referenceDistance)
        assertNear(0.5f, coefficients.c0)
        assertNear(3.0f, coefficients.c1)
        assertNear(0.0f, coefficients.c2)
    }

    @Test
    fun metricsAreComputedAgainstRecordedReferenceWeight() {
        val result = CalibrationComparisonEngine.compare(
            samples = listOf(
                sample(distanceRuntime = 1.0f, weightKg = 0.0f),
                sample(distanceRuntime = 2.0f, weightKg = 2.0f),
                sample(distanceRuntime = 3.0f, weightKg = 4.0f),
                sample(distanceRuntime = 4.0f, weightKg = 6.0f),
            ),
        )

        val linearMetrics = assertNotNull(result.linear.metrics)
        assertEquals(4, linearMetrics.pointCount)
        assertNear(0.0f, linearMetrics.meanAbsoluteErrorKg)
        assertNear(0.0f, linearMetrics.maxAbsoluteErrorKg)
    }

    @Test
    fun monotonicCheckFlagsNonMonotonicQuadraticCandidate() {
        val result = CalibrationComparisonEngine.compare(
            samples = listOf(
                sample(distanceRuntime = 1.0f, weightKg = 0.0f),
                sample(distanceRuntime = 1.5f, weightKg = 7.5f),
                sample(distanceRuntime = 2.0f, weightKg = 10.0f),
                sample(distanceRuntime = 2.5f, weightKg = 7.5f),
                sample(distanceRuntime = 3.5f, weightKg = -12.5f),
            ),
        )

        assertEquals(false, result.quadratic.monotonic)
    }

    @Test
    fun insufficientPointsDoNotCrashAndReportUnavailableFits() {
        val singlePoint = CalibrationComparisonEngine.compare(
            samples = listOf(sample(distanceRuntime = 1.0f, weightKg = 5.0f)),
        )
        assertFalse(singlePoint.linear.isAvailable)
        assertEquals(2, singlePoint.linear.requiredPointCount)
        assertFalse(singlePoint.quadratic.isAvailable)
        assertEquals(3, singlePoint.quadratic.requiredPointCount)

        val twoPoints = CalibrationComparisonEngine.compare(
            samples = listOf(
                sample(distanceRuntime = 1.0f, weightKg = 0.0f),
                sample(distanceRuntime = 2.0f, weightKg = 7.0f),
            ),
        )
        assertTrue(twoPoints.linear.isAvailable)
        assertFalse(twoPoints.quadratic.isAvailable)
    }

    @Test
    fun explicitEmptyDistanceAllowsFitWithoutZeroWeightSample() {
        val result = CalibrationComparisonEngine.compare(
            samples = listOf(
                sample(distanceRuntime = 1.5f, weightKg = 2.0f),
                sample(distanceRuntime = 2.0f, weightKg = 4.0f),
                sample(distanceRuntime = 2.5f, weightKg = 6.0f),
            ),
            emptyDistanceMm = 100.0f,
        )

        val linear = result.linear
        assertTrue(linear.isAvailable)
        val coefficients = assertNotNull(linear.coefficients)
        assertNear(1.0f, coefficients.referenceDistance)
        assertNear(0.0f, coefficients.c0)
        assertNear(4.0f, coefficients.c1)
    }

    @Test
    fun confirmedEmptyCountsOnceForLinearAndQuadraticFits() {
        val load = CalibrationFitSample(110f, 10f)
        val loads = listOf(load, CalibrationFitSample(120f, 20f))
        val linear = CalibrationComparisonEngine.compare(listOf(load), emptyDistanceMm = 100f)
        assertEquals(1, linear.sampleCount)
        assertTrue(linear.linear.isAvailable)
        assertFalse(linear.quadratic.isAvailable)
        val quadratic = CalibrationComparisonEngine.compare(loads, emptyDistanceMm = 100f).quadratic
        assertTrue(quadratic.isAvailable)
        assertEquals(3, quadratic.sampleCount)
        assertNear(0f, assertNotNull(quadratic.metrics).emptyPointErrorKg)

        val explicitZero = CalibrationFitSample(100f, 0f)
        val repeated = CalibrationComparisonEngine.compare(loads + explicitZero, emptyDistanceMm = 100f)
        assertEquals(3, repeated.quadratic.sampleCount)
        assertEquals(quadratic.coefficients, repeated.quadratic.coefficients)
        val outOfRange = CalibrationComparisonEngine.compare(loads, emptyDistanceMm = 1f)
        assertEquals("DISTANCE_OUT_OF_RANGE", outOfRange.linear.failureReason)
    }

    private fun sample(distanceRuntime: Float, weightKg: Float): CalibrationFitSample {
        return CalibrationFitSample(
            distanceMm = distanceRuntime * CALIBRATION_DISTANCE_RUNTIME_DIVISOR,
            referenceWeightKg = weightKg,
        )
    }

    private fun assertNear(expected: Float, actual: Float, tolerance: Float = 1e-4f) {
        assertTrue(abs(expected - actual) <= tolerance, "Expected $expected, actual $actual")
    }
}
