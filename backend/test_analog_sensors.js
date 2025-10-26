import { createClient } from '@supabase/supabase-js';
import dotenv from 'dotenv';

dotenv.config();

const supabaseUrl = process.env.SUPABASE_URL;
const supabaseKey = process.env.SUPABASE_SERVICE_ROLE_KEY || process.env.SUPABASE_ANON_KEY;

const supabase = createClient(supabaseUrl, supabaseKey);

async function testAnalogSensors() {
  console.log('🧪 Testing analog sensor data insertion...');

  try {
    // First, insert a tank reading for TOP_TANK
    console.log('📊 Inserting test tank reading for TOP_TANK...');
    const { data: tankData, error: tankError } = await supabase
      .from('tank_readings')
      .insert({
        esp32_id: 'TOP_TANK',
        tank_type: 'top_tank',
        level_percentage: 45.0,
        level_liters: 450.0,
        sensor_health: 'good',
        battery_voltage: 12.0,
        signal_strength: -45,
        float_switch: false,
        motor_running: false,
        manual_override: false,
        auto_mode_enabled: true
      })
      .select();

    if (tankError) {
      console.error('❌ Error inserting tank reading:', tankError);
      return;
    } else {
      console.log('✅ Tank reading inserted successfully:', tankData[0]);
    }

    // Now insert device status with analog sensors
    console.log('🔌 Inserting device status with analog sensors...');
    const { data: statusData, error: statusError } = await supabase
      .from('device_status')
      .insert({
        device_id: 'TOP_TANK',
        timestamp: new Date().toISOString(),
        water_level_cm: 54.0,
        water_percentage: 45.0,
        water_volume_l: 450.0,
        wifi_connected: true,
        backend_available: true,
        sump_esp32_available: false,
        alert_active: false,
        emergency_stop_active: false,
        system_healthy: true,
        uptime_seconds: 3600,
        free_heap: 150000,
        ultrasonic_level: 54.0,
        ultrasonic_percentage: 45.0,
        ultrasonic_valid: true,
        ultrasonic_reliability: 0.85,
        fused_level: 54.0,
        fused_percentage: 45.0,
        sensor_reliability: 0.9,
        // Analog sensors data
        analog_sensors_1_name: 'Low_Level_25%',
        analog_sensors_1_raw_value: 0.15,
        analog_sensors_1_percentage: 15.0,
        analog_sensors_1_filtered_value: 0.14,
        analog_sensors_1_is_connected: true,
        analog_sensors_1_last_read_time: Date.now(),
        analog_sensors_2_name: 'Mid_Level_50%',
        analog_sensors_2_raw_value: 0.05,
        analog_sensors_2_percentage: 5.0,
        analog_sensors_2_filtered_value: 0.04,
        analog_sensors_2_is_connected: true,
        analog_sensors_2_last_read_time: Date.now(),
        analog_sensors_3_name: 'High_Level_75%',
        analog_sensors_3_raw_value: 0.02,
        analog_sensors_3_percentage: 2.0,
        analog_sensors_3_filtered_value: 0.02,
        analog_sensors_3_is_connected: true,
        analog_sensors_3_last_read_time: Date.now(),
        analog_sensors_4_name: 'Full_Level_90%',
        analog_sensors_4_raw_value: 0.01,
        analog_sensors_4_percentage: 1.0,
        analog_sensors_4_filtered_value: 0.01,
        analog_sensors_4_is_connected: true,
        analog_sensors_4_last_read_time: Date.now(),
        last_motor_command: '',
        motor_command_time: 0,
        motor_command_sent: false,
        control_percentage: 45.0
      })
      .select();

    if (statusError) {
      console.error('❌ Error inserting device status:', statusError);
    } else {
      console.log('✅ Device status with analog sensors inserted successfully');
      console.log('🎯 Analog sensors data:', {
        sensor1: {
          name: statusData[0].analog_sensors_1_name,
          percentage: statusData[0].analog_sensors_1_percentage,
          connected: statusData[0].analog_sensors_1_is_connected
        },
        sensor2: {
          name: statusData[0].analog_sensors_2_name,
          percentage: statusData[0].analog_sensors_2_percentage,
          connected: statusData[0].analog_sensors_2_is_connected
        },
        sensor3: {
          name: statusData[0].analog_sensors_3_name,
          percentage: statusData[0].analog_sensors_3_percentage,
          connected: statusData[0].analog_sensors_3_is_connected
        },
        sensor4: {
          name: statusData[0].analog_sensors_4_name,
          percentage: statusData[0].analog_sensors_4_percentage,
          connected: statusData[0].analog_sensors_4_is_connected
        }
      });
    }

    console.log('✅ Test data inserted. Check the frontend to see if manual sensors appear.');

  } catch (error) {
    console.error('❌ Test failed:', error);
  }
}

// Run the test
testAnalogSensors();