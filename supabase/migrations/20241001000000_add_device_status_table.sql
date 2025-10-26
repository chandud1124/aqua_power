-- Create device_status table for ESP32 sensor data
CREATE TABLE IF NOT EXISTS device_status (
  id BIGSERIAL PRIMARY KEY,
  device_id TEXT NOT NULL,
  timestamp TIMESTAMPTZ DEFAULT NOW(),

  -- Basic status
  water_level_cm DECIMAL(6,2),
  water_percentage DECIMAL(5,2),
  water_volume_l DECIMAL(8,2),
  wifi_connected BOOLEAN DEFAULT false,
  backend_available BOOLEAN DEFAULT false,
  sump_esp32_available BOOLEAN DEFAULT false,
  alert_active BOOLEAN DEFAULT false,
  emergency_stop_active BOOLEAN DEFAULT false,
  system_healthy BOOLEAN DEFAULT true,
  uptime_seconds INTEGER,
  free_heap INTEGER,

  -- Ultrasonic sensor data
  ultrasonic_level DECIMAL(6,2),
  ultrasonic_percentage DECIMAL(5,2),
  ultrasonic_valid BOOLEAN,
  ultrasonic_reliability DECIMAL(3,2),

  -- Fused sensor data
  fused_level DECIMAL(6,2),
  fused_percentage DECIMAL(5,2),
  sensor_reliability DECIMAL(3,2),

  -- Analog sensors (up to 4 sensors)
  analog_sensors_1_name TEXT,
  analog_sensors_1_raw_value DECIMAL(5,3),
  analog_sensors_1_percentage DECIMAL(5,2),
  analog_sensors_1_filtered_value DECIMAL(5,3),
  analog_sensors_1_is_connected BOOLEAN,
  analog_sensors_1_last_read_time BIGINT,

  analog_sensors_2_name TEXT,
  analog_sensors_2_raw_value DECIMAL(5,3),
  analog_sensors_2_percentage DECIMAL(5,2),
  analog_sensors_2_filtered_value DECIMAL(5,3),
  analog_sensors_2_is_connected BOOLEAN,
  analog_sensors_2_last_read_time BIGINT,

  analog_sensors_3_name TEXT,
  analog_sensors_3_raw_value DECIMAL(5,3),
  analog_sensors_3_percentage DECIMAL(5,2),
  analog_sensors_3_filtered_value DECIMAL(5,3),
  analog_sensors_3_is_connected BOOLEAN,
  analog_sensors_3_last_read_time BIGINT,

  analog_sensors_4_name TEXT,
  analog_sensors_4_raw_value DECIMAL(5,3),
  analog_sensors_4_percentage DECIMAL(5,2),
  analog_sensors_4_filtered_value DECIMAL(5,3),
  analog_sensors_4_is_connected BOOLEAN,
  analog_sensors_4_last_read_time BIGINT,

  -- Motor control data
  last_motor_command TEXT,
  motor_command_time BIGINT,
  motor_command_sent BOOLEAN,
  control_percentage DECIMAL(5,2)
);

-- Create indexes
CREATE INDEX IF NOT EXISTS idx_device_status_device_id ON device_status(device_id);
CREATE INDEX IF NOT EXISTS idx_device_status_timestamp ON device_status(timestamp DESC);

-- Enable RLS
ALTER TABLE device_status ENABLE ROW LEVEL SECURITY;

-- Create policies
CREATE POLICY "Allow all operations on device_status" ON device_status FOR ALL USING (true);