#pragma once
// Rechnet zwischen Abtastraten um, wenn Datei und Projekt verschieden sind. Gefensterter Sinc (Kaiser),
// ohne inneren Zustand: Jede Stelle ergibt immer denselben Wert, egal wo die Wiedergabe beginnt.
#include <cmath>
#include <vector>

namespace rm
{
class Resampler
{
public:
    static const Resampler& get()
    {
        static const Resampler r;
        return r;
    }

    /** Samples, die links und rechts der Stelle gebraucht werden. */
    static int reach (double step) noexcept { return (int) std::ceil (halfWidth * std::fmax (1.0, step)) + 1; }

    /** Addiert n Werte ab x[position], Abstand step. */
    void add (const float* x, double position, double step, float* out, int n, float gain) const noexcept
    {
        const double cutoff = std::fmin (1.0, 1.0 / step), scale = cutoff * gain;
        for (int i = 0; i < n; ++i)
        {
            const double at = position + i * step;
            const int centre = (int) at, span = reach (step) - 1;
            double sum = 0.0;
            for (int k = centre - span + 1; k <= centre + span; ++k)
            {
                const double d = std::abs (at - k) * cutoff * perUnit;
                const int j = (int) d;
                if (j < size - 1)
                    sum += x[k] * (table[(size_t) j] + (d - j) * (table[(size_t) j + 1] - table[(size_t) j]));
            }
            out[i] += (float) (scale * sum);
        }
    }

private:
    static constexpr int halfWidth = 32, perUnit = 512, size = halfWidth * perUnit + 1;

    Resampler() : table ((size_t) size)
    {
        const double pi = 3.14159265358979323846, beta = 10.0, roll = 0.95; // Sperrdaempfung rund 100 dB
        const auto bessel = [] (double v) {
            double s = 1.0, t = 1.0;
            for (int k = 1; k < 40; ++k)
                s += t *= (v / (2.0 * k)) * (v / (2.0 * k));
            return s;
        };
        for (int i = 0; i < size; ++i)
        {
            const double t = (double) i / perUnit, w = t / halfWidth;
            const double sinc = i == 0 ? roll : std::sin (pi * roll * t) / (pi * t);
            table[(size_t) i] = sinc * bessel (beta * std::sqrt (std::fmax (0.0, 1.0 - w * w))) / bessel (beta);
        }
    }
    std::vector<double> table;
};
} // namespace rm
