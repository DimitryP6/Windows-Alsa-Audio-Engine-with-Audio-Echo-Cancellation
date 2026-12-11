import numpy as np
import matplotlib.pyplot as plt
from scipy.io import wavfile
from math import gcd
from scipy.signal import resample_poly


# Step 1: simulate the data.
FS = 16000 #Hz
EXPONENT_FACTOR = 5
def make_room(fs, delay_ms = 50, tail_ms = 64, gain = 0.5, seed = 0, exp_fac = EXPONENT_FACTOR):
    """
    Given the sampling frequency, delay and tail time, and the gain, 
    produces the weights of the room echo.
    """
    rng = np.random.default_rng(seed)
    sample_delay = int(delay_ms * fs / 1000)
    sample_tail = int(tail_ms * fs / 1000)
    tau = sample_tail / exp_fac
    tail = rng.standard_normal(sample_tail) * np.exp(-np.arange(sample_tail) / tau)
    tail *= gain / np.linalg.norm(tail)
    return (np.concatenate([np.zeros(sample_delay), tail]), sample_delay, sample_tail)
def load_wav(path, fs):
    """
    Given a wav. filepath, opens the file with samples matching the given sampling rate.
    """
    rate, data = wavfile.read(path)
    if data.ndim > 1:
        data = data[:, 0]  # keep the left channel.
    if data.dtype == np.int8:
        data = data.astype(np.float64) / 2**7
    elif data.dtype == np.int16:
        data = data.astype(np.float64) / 2**15
    elif data.dtype == np.int32:
        data = data.astype(np.float64) / 2**31
    else:
        data = data.astype(np.float64)
    if rate != fs:
        g = gcd(fs, rate)
        data = resample_poly(data, fs // g, rate // g)
    return data
delay = np.zeros(int(0.05 * FS))
np.random.seed(0)
x =  np.tile(load_wav("dry_percussions.wav", FS), 6)
N = len(x)
w_true, w_delay, w_taps = make_room(FS)
d = np.convolve(x, w_true, mode = "full")[:N] + 0.001 * np.random.randn(N) # mic -> echo + noise

def nlms(x, d, mu = 0.01, eps = 1e-2, s = 3):
    """
    Given data and the desired output, as well as the step size, error, and weight count,
    returns an approximation of the weight array on given data to get desired output.
    Arguments:
        x: is the given data, from oldest sample to newest sample.
        d: is the desired output, from oldest output to newest output.
        mu: is the learning step size.
        eps: is the normalization error to be added.
        s: is the size of the weight array for the desired output.
    Return:
        the weight array, with weights sorted from newest sample to oldest sample,
        such that when convoluted with x, will approximately produce the desired output.
    """
    n = len(x)
    w_est = np.zeros(s)
    e = np.zeros(n)
    # Adjust from oldest sample to newest.
    for i in range(s-1, n):
        x_i = x[(i - s + 1) : i + 1]
        y = w_est @ x_i
        e[i] = d[i] - y
        w_est += ((mu * e[i] * x_i) / (x_i.T @ x_i + eps))
    return w_est[::-1], e

# Step 2: Run NLMS
MU = 0.5
w_est_keep, e_keep = nlms(x = x, d = d, mu = MU, s = w_delay + w_taps)
x_shift = np.concatenate([np.zeros(w_delay), x[:N - w_delay]])
w_est_shift, e_shift = nlms(x = x_shift, d = d, mu = MU, s =  w_taps)

# Step 3: Performance metrics and plots
mse = np.mean(e_keep**2)
WINDOW = FS // 10
NOISE_POWER = 0.001 ** 2
def erle_db(d, e, window, start, noise_power, last_fraction = 0.25):
    """
    Moving-average ERLE in dB, skipping the first `start` samples (before the filter outputs).
    """
    k = np.ones(window) / window
    p_d = np.convolve(d[start:] ** 2, k, mode = "valid")
    p_e = np.convolve(e[start:] ** 2, k, mode = "valid")
    curve = 10 * np.log10((p_d + 1e-12) / (p_e + 1e-12))
    active = p_d > 10 * noise_power  # mic at least 10 dB above the noise floor.
    curve[~active] = np.nan
    active[: int(len(active) * (1 - last_fraction))] = False  # keep only the end.
    converged = 10 * np.log10(p_d[active].sum() / p_e[active].sum())
    return curve, converged

start_keep = w_delay + w_taps - 1
start_shift = w_taps - 1
erle_keep, conv_keep = erle_db(d, e_keep, WINDOW, start_keep, NOISE_POWER)
erle_shift, conv_shift = erle_db(d, e_shift, WINDOW, start_shift, NOISE_POWER)
# Time axis in seconds: each ERLE value is stamped at the end of its window.
t_keep = (start_keep + WINDOW - 1 + np.arange(len(erle_keep))) / FS
t_shift = (start_shift + WINDOW - 1 + np.arange(len(erle_shift))) / FS
# Plotting
plt.figure(figsize=(14, 5))
plt.subplot(1, 4, 1)
plt.plot(e_keep, label='Error Signal')
plt.title('Error Signal Over Time')
plt.xlabel('Sample')
plt.ylabel('Error')
plt.legend()
plt.subplot(1, 4, 2)
plt.plot(w_true, label='True Coefficients', marker='o')
plt.plot(w_est_keep, label='Estimated Coefficients', marker='x')
plt.title('Filter Coefficients')
plt.xlabel('Coefficient Index')
plt.ylabel('Value')
plt.legend()
plt.subplot(1, 4, 3)
plt.plot(t_keep, erle_keep, label = 'ERLE KEEP')
plt.subplot(1, 4, 4)
plt.plot(t_shift, erle_shift, label = 'ERLE SHIFT')
plt.title('Echo Return Loss Enhancement')
plt.xlabel('Sample')
plt.ylabel('Erle (dB)')
plt.legend()
plt.tight_layout()
plt.show()
# Interpretations
print(f"Converged ERLE KEEP: {conv_keep:.1f} dB, SHIFT: {conv_shift:.1f} dB")
print(f"Mean Squared Error: {mse}")


# Source: https://gist.github.com/agramfort/9eab9f7488d7a32f77745875375ec2ad