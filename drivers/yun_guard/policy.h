/* Temperatures in milli-Celsius. Invalid readings select the strongest cap. */
static int next_level(int old, int err, int temp)
{
 if (err || temp < -20000 || temp > 150000 || temp >= 85000) return 3;
 if (old >= 3 && temp > 80000) return 3;
 if (temp >= 78000 || (old >= 2 && temp > 73000)) return 2;
 if (temp >= 70000 || (old >= 1 && temp > 65000)) return 1;
 return 0;
}
