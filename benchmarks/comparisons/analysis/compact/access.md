# Vector construction and single-threaded access

See [methodology and build labels](README.md#retained-rows-and-subsequent-access). Times are medians. Gains compare paired throughput.

## P vs M

| Data | Workers | Work | M ms | P ms | Gain | Wins | M first | P first |
|---|---:|---|---:|---:|---:|---:|---:|---:|
| quoted | 1 | Build | 1061.3 | 1049.8 | +0.2% | 3/6 | +5.8% | -5.4% |
| quoted | 1 | Build + column | 1074.6 | 1107.5 | -2.6% | 2/6 | -2.7% | +4.0% |
| quoted | 1 | Build + full | 1450.0 | 1372.6 | +6.1% | 5/6 | +11.6% | +1.7% |
| quoted | 1 | Build + five | 3020.7 | 2671.1 | +13.3% | 6/6 | +19.0% | +11.6% |
| quoted | 1 | Column only | 54.4 | 47.6 | +14.2% | 6/6 | +22.8% | +8.5% |
| quoted | 1 | Full only | 394.5 | 322.5 | +23.2% | 6/6 | +32.9% | +21.4% |
| quoted | 1 | Five only | 1968.4 | 1623.0 | +22.2% | 6/6 | +28.2% | +20.9% |
| quoted | 4 | Build | 567.4 | 606.0 | -7.4% | 0/6 | -7.1% | -7.7% |
| quoted | 4 | Build + column | 645.6 | 658.4 | -6.8% | 2/6 | -5.1% | -8.6% |
| quoted | 4 | Build + full | 964.0 | 929.4 | +3.2% | 4/6 | +4.0% | +3.0% |
| quoted | 4 | Build + five | 2561.7 | 2227.2 | +14.0% | 6/6 | +14.6% | +13.4% |
| quoted | 4 | Column only | 58.8 | 48.8 | +19.2% | 6/6 | +15.3% | +23.2% |
| quoted | 4 | Full only | 396.6 | 327.0 | +22.2% | 6/6 | +23.6% | +20.8% |
| quoted | 4 | Five only | 1994.3 | 1627.1 | +22.1% | 6/6 | +22.4% | +21.7% |
| quoted | 12 | Build | 380.3 | 426.7 | -10.3% | 0/6 | -9.4% | -12.1% |
| quoted | 12 | Build + column | 433.8 | 493.3 | -8.3% | 0/6 | -7.3% | -9.3% |
| quoted | 12 | Build + full | 771.6 | 750.2 | +3.5% | 6/6 | +10.1% | +1.6% |
| quoted | 12 | Build + five | 2389.0 | 2061.2 | +16.3% | 6/6 | +17.7% | +15.5% |
| quoted | 12 | Column only | 53.2 | 47.9 | +13.9% | 6/6 | +14.2% | +13.6% |
| quoted | 12 | Full only | 391.3 | 322.2 | +22.2% | 6/6 | +36.6% | +19.6% |
| quoted | 12 | Five only | 2015.5 | 1637.0 | +23.1% | 6/6 | +23.2% | +23.1% |
| payroll | 1 | Build | 124.3 | 132.9 | -4.7% | 2/6 | -9.9% | -4.7% |
| payroll | 1 | Build + column | 126.0 | 137.0 | -4.8% | 0/6 | -4.2% | -8.5% |
| payroll | 1 | Build + full | 200.1 | 190.0 | +6.9% | 5/6 | +1.4% | +8.7% |
| payroll | 1 | Build + five | 472.9 | 408.7 | +15.6% | 6/6 | +14.3% | +16.2% |
| payroll | 1 | Column only | 2.9 | 2.9 | +2.3% | 5/6 | +2.2% | +2.4% |
| payroll | 1 | Full only | 69.8 | 55.0 | +27.7% | 6/6 | +26.7% | +28.7% |
| payroll | 1 | Five only | 344.3 | 274.1 | +25.3% | 6/6 | +26.4% | +24.3% |
| payroll | 4 | Build | 69.3 | 73.0 | -2.7% | 2/6 | -2.0% | -12.4% |
| payroll | 4 | Build + column | 69.2 | 75.7 | -6.8% | 0/6 | -6.7% | -7.0% |
| payroll | 4 | Build + full | 138.3 | 128.6 | +9.6% | 6/6 | +10.7% | +1.5% |
| payroll | 4 | Build + five | 411.9 | 352.2 | +17.2% | 6/6 | +17.3% | +13.0% |
| payroll | 4 | Column only | 3.0 | 3.4 | -6.8% | 1/6 | -15.5% | -4.7% |
| payroll | 4 | Full only | 68.9 | 55.6 | +23.0% | 6/6 | +24.4% | +19.9% |
| payroll | 4 | Five only | 341.1 | 280.1 | +21.5% | 6/6 | +22.7% | +20.5% |
| payroll | 12 | Build | 43.3 | 48.1 | -8.4% | 0/6 | -7.9% | -9.5% |
| payroll | 12 | Build + column | 47.8 | 51.7 | -6.3% | 1/6 | -12.8% | -1.4% |
| payroll | 12 | Build + full | 113.2 | 104.2 | +6.6% | 5/6 | +6.6% | +6.6% |
| payroll | 12 | Build + five | 385.6 | 334.2 | +14.5% | 6/6 | +13.7% | +18.2% |
| payroll | 12 | Column only | 3.2 | 3.5 | -13.0% | 2/6 | -27.3% | -1.6% |
| payroll | 12 | Full only | 67.8 | 56.4 | +20.1% | 6/6 | +19.4% | +20.9% |
| payroll | 12 | Five only | 341.2 | 288.1 | +18.2% | 6/6 | +17.4% | +23.2% |

## Q vs P

| Data | Workers | Work | P ms | Q ms | Gain | Wins | P first | Q first |
|---|---:|---|---:|---:|---:|---:|---:|---:|
| quoted | 1 | Build | 1049.8 | 1009.4 | +2.9% | 3/6 | -3.0% | +9.0% |
| quoted | 1 | Build + column | 1107.5 | 1022.4 | +6.7% | 5/6 | +7.3% | +5.3% |
| quoted | 1 | Build + full | 1372.6 | 1329.7 | +2.2% | 3/6 | -1.6% | +6.0% |
| quoted | 1 | Build + five | 2671.1 | 2615.1 | +1.2% | 3/6 | -0.2% | +2.7% |
| quoted | 1 | Column only | 47.6 | 49.9 | +0.1% | 3/6 | -0.1% | +0.3% |
| quoted | 1 | Full only | 322.5 | 327.0 | -2.1% | 1/6 | -1.1% | -2.8% |
| quoted | 1 | Five only | 1623.0 | 1615.8 | -0.3% | 3/6 | +0.4% | -1.1% |
| quoted | 4 | Build | 606.0 | 598.3 | +0.5% | 3/6 | +3.5% | -0.9% |
| quoted | 4 | Build + column | 658.4 | 632.8 | +5.4% | 6/6 | +0.7% | +8.0% |
| quoted | 4 | Build + full | 929.4 | 921.8 | -0.2% | 3/6 | +2.0% | -1.4% |
| quoted | 4 | Build + five | 2227.2 | 2210.6 | +0.5% | 4/6 | +1.7% | -0.0% |
| quoted | 4 | Column only | 48.8 | 49.8 | -0.0% | 3/6 | +5.2% | -7.6% |
| quoted | 4 | Full only | 327.0 | 324.0 | -0.4% | 3/6 | -0.8% | +0.0% |
| quoted | 4 | Five only | 1627.1 | 1616.3 | +0.6% | 5/6 | +2.5% | +0.2% |
| quoted | 12 | Build | 426.7 | 411.3 | +3.0% | 4/6 | +5.4% | +1.4% |
| quoted | 12 | Build + column | 493.3 | 495.1 | +1.5% | 4/6 | +3.9% | +0.9% |
| quoted | 12 | Build + full | 750.2 | 735.2 | +1.2% | 3/6 | +4.2% | -0.5% |
| quoted | 12 | Build + five | 2061.2 | 2056.0 | -1.0% | 2/6 | +1.8% | -1.6% |
| quoted | 12 | Column only | 47.9 | 49.7 | -1.0% | 2/6 | +0.4% | -1.8% |
| quoted | 12 | Full only | 322.2 | 325.3 | -1.7% | 2/6 | -1.6% | -1.8% |
| quoted | 12 | Five only | 1637.0 | 1647.2 | -1.3% | 2/6 | +0.0% | -1.7% |
| payroll | 1 | Build | 132.9 | 127.6 | +5.3% | 6/6 | +6.7% | +3.8% |
| payroll | 1 | Build + column | 137.0 | 132.5 | +1.6% | 4/6 | +2.7% | -2.4% |
| payroll | 1 | Build + full | 190.0 | 182.1 | +4.2% | 5/6 | +4.9% | +3.5% |
| payroll | 1 | Build + five | 408.7 | 405.0 | +0.3% | 3/6 | -0.1% | +0.6% |
| payroll | 1 | Column only | 2.9 | 3.0 | -4.4% | 2/6 | -3.3% | -5.6% |
| payroll | 1 | Full only | 55.0 | 54.6 | -0.2% | 3/6 | +0.3% | -0.7% |
| payroll | 1 | Five only | 274.1 | 276.2 | -0.8% | 1/6 | -0.8% | -0.7% |
| payroll | 4 | Build | 73.0 | 73.9 | -0.9% | 3/6 | -2.0% | +2.2% |
| payroll | 4 | Build + column | 75.7 | 74.7 | +1.5% | 4/6 | -2.2% | +5.5% |
| payroll | 4 | Build + full | 128.6 | 129.3 | -1.3% | 3/6 | -3.5% | +2.6% |
| payroll | 4 | Build + five | 352.2 | 354.7 | -1.1% | 2/6 | -1.8% | +0.4% |
| payroll | 4 | Column only | 3.4 | 2.9 | +10.5% | 4/6 | -3.2% | +24.5% |
| payroll | 4 | Full only | 55.6 | 54.5 | +2.2% | 4/6 | +2.1% | +2.3% |
| payroll | 4 | Five only | 280.1 | 281.6 | -0.8% | 2/6 | -1.7% | -0.1% |
| payroll | 12 | Build | 48.1 | 47.2 | +0.2% | 3/6 | -6.4% | +2.2% |
| payroll | 12 | Build + column | 51.7 | 53.0 | -2.0% | 1/6 | -4.3% | -0.9% |
| payroll | 12 | Build + full | 104.2 | 104.9 | -0.4% | 3/6 | -3.1% | +2.1% |
| payroll | 12 | Build + five | 334.2 | 334.7 | +0.5% | 3/6 | -1.0% | +5.9% |
| payroll | 12 | Column only | 3.5 | 3.2 | +9.2% | 3/6 | -0.4% | +18.7% |
| payroll | 12 | Full only | 56.4 | 57.4 | +1.0% | 3/6 | -5.1% | +2.0% |
| payroll | 12 | Five only | 288.1 | 281.4 | +2.9% | 4/6 | +2.2% | +6.5% |
